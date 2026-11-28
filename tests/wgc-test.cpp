// wgc-test.cpp — 独立验证 Windows Graphics Capture 能否捕获目标窗口
//
// 用途：在不牵涉 OBS 的前提下，确认 IGraphicsCaptureItemInterop::CreateForWindow
//       对 UIPlatform（跨进程 Owner 的 WS_EX_TOOLWINDOW 窗口）是否可用，
//       并把首帧存成 PNG 供肉眼确认（判定"黑屏"还是"真有画面"）。
//
// 编译（MSVC x64，需在 "x64 Native Tools Command Prompt" 中执行）：
//   cl /std:c++17 /EHsc /O2 /DUNICODE /D_UNICODE wgc-test.cpp ^
//      /link d3d11.lib dxgi.lib dwmapi.lib windowscodecs.lib ole32.lib
//
// 用法：
//   wgc-test.exe                 # 按 类名+标题 自动查找 UIPlatform
//   wgc-test.exe 0x5D14DA        # 指定 HWND
//   wgc-test.exe --client        # 使用 ClientAreaOnly

#include <winrt/base.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Graphics.Capture.h>
#include <winrt/Windows.Graphics.DirectX.h>
#include <winrt/Windows.Graphics.DirectX.Direct3D11.h>

#include <windows.graphics.capture.interop.h>
#include <windows.graphics.directx.direct3d11.interop.h>

#include <d3d11.h>
#include <dxgi1_2.h>
#include <dwmapi.h>
#include <wincodec.h>
#include <wrl/client.h>

#include <cstdio>
#include <string>
#include <vector>
#include <chrono>
#include <thread>
#include <atomic>

#include <fcntl.h>
#include <io.h>

using namespace winrt;
namespace wgc = winrt::Windows::Graphics::Capture;
namespace wdx = winrt::Windows::Graphics::DirectX;
namespace wd3d = winrt::Windows::Graphics::DirectX::Direct3D11;

#define CHECK(expr)                                                                  \
	do {                                                                         \
		HRESULT _hr = (expr);                                                \
		if (FAILED(_hr)) {                                                   \
			wprintf(L"[FAIL] %hs -> HRESULT 0x%08X\n", #expr, (unsigned)_hr); \
			return _hr;                                                  \
		}                                                                    \
	} while (0)

static const wchar_t *HresultName(HRESULT hr)
{
	switch (hr) {
	case S_OK:
		return L"S_OK";
	case E_INVALIDARG:
		return L"E_INVALIDARG (窗口不可被捕获 / 参数无效)";
	case E_ACCESSDENIED:
		return L"E_ACCESSDENIED (权限不足)";
	case E_NOTIMPL:
		return L"E_NOTIMPL";
	case E_NOINTERFACE:
		return L"E_NOINTERFACE";
	case DXGI_ERROR_UNSUPPORTED:
		return L"DXGI_ERROR_UNSUPPORTED";
	case 0x80070490:
		return L"ERROR_NOT_FOUND (元素不存在)";
	default:
		return L"(见 winerror.h)";
	}
}

// ---------------------------------------------------------------- 窗口查找

struct WinQuery {
	DWORD pid = 0;
	std::wstring cls;
	std::wstring title;
};

HWND g_found = nullptr;

static BOOL CALLBACK FindProc(HWND hwnd, LPARAM lp)
{
	auto *q = reinterpret_cast<WinQuery *>(lp);

	wchar_t cls[256] = {};
	GetClassNameW(hwnd, cls, 256);
	if (q->cls != cls)
		return TRUE;

	wchar_t title[512] = {};
	GetWindowTextW(hwnd, title, 512);
	if (q->title != title)
		return TRUE;

	GetWindowThreadProcessId(hwnd, &q->pid);
	g_found = hwnd;
	return FALSE;
}

static HWND FindTarget(const std::wstring &cls, const std::wstring &title)
{
	g_found = nullptr;
	WinQuery q;
	q.cls = cls;
	q.title = title;
	EnumWindows(FindProc, reinterpret_cast<LPARAM>(&q));
	return g_found;
}

// ---------------------------------------------------------------- 窗口信息打印

static void DumpWindowInfo(HWND hwnd)
{
	LONG_PTR style = GetWindowLongPtrW(hwnd, GWL_STYLE);
	LONG_PTR ex = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);

	wchar_t cls[256] = {}, title[512] = {};
	GetClassNameW(hwnd, cls, 256);
	GetWindowTextW(hwnd, title, 512);

	RECT r = {};
	GetWindowRect(hwnd, &r);
	RECT c = {};
	GetClientRect(hwnd, &c);

	DWORD pid = 0;
	GetWindowThreadProcessId(hwnd, &pid);

	int cloaked = -1;
	// DWMWA_CLOAKED = 14
	DwmGetWindowAttribute(hwnd, 14, &cloaked, sizeof(cloaked));

	wprintf(L"--- 目标窗口 ---\n");
	wprintf(L"  HWND      : 0x%08X\n", (unsigned)(uintptr_t)hwnd);
	wprintf(L"  PID       : %lu\n", pid);
	wprintf(L"  类名      : %s\n", cls);
	wprintf(L"  标题      : %s\n", title);
	wprintf(L"  Style     : 0x%08X\n", (unsigned)style);
	wprintf(L"  ExStyle   : 0x%08X\n", (unsigned)ex);
	wprintf(L"  Visible   : %s\n", IsWindowVisible(hwnd) ? L"true" : L"false");
	wprintf(L"  Iconic    : %s\n", IsIconic(hwnd) ? L"true" : L"false");
	wprintf(L"  Cloaked   : %d\n", cloaked);
	wprintf(L"  WindowRect: %ld,%ld %ldx%ld\n", r.left, r.top, r.right - r.left, r.bottom - r.top);
	wprintf(L"  ClientRect: %ldx%ld\n", c.right, c.bottom);
	wprintf(L"  GW_OWNER  : 0x%08X\n", (unsigned)(uintptr_t)GetWindow(hwnd, GW_OWNER));
	wprintf(L"  GetParent : 0x%08X\n", (unsigned)(uintptr_t)GetParent(hwnd));
	wprintf(L"\n");
}

// ---------------------------------------------------------------- D3D11

static HRESULT CreateD3DDevice(ID3D11Device **out_dev, ID3D11DeviceContext **out_ctx)
{
	UINT flags = D3D11_CREATE_DEVICE_BGRA_SUPPORT;
	Microsoft::WRL::ComPtr<ID3D11Device> dev;
	Microsoft::WRL::ComPtr<ID3D11DeviceContext> ctx;
	D3D_FEATURE_LEVEL levels[] = {D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0,
				      D3D_FEATURE_LEVEL_10_1, D3D_FEATURE_LEVEL_10_0};

	HRESULT hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, flags, levels,
				       _countof(levels), D3D11_SDK_VERSION, dev.GetAddressOf(),
				       nullptr, ctx.GetAddressOf());
	if (FAILED(hr)) {
		wprintf(L"[WARN] 硬件 D3D11 设备创建失败 (0x%08X)，改用 WARP\n", (unsigned)hr);
		hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, flags, levels,
				       _countof(levels), D3D11_SDK_VERSION, dev.GetAddressOf(),
				       nullptr, ctx.GetAddressOf());
	}
	if (FAILED(hr))
		return hr;

	*out_dev = dev.Detach();
	*out_ctx = ctx.Detach();
	return S_OK;
}

static HRESULT WrapD3DDevice(ID3D11Device *dev, wd3d::IDirect3DDevice *out)
{
	Microsoft::WRL::ComPtr<IDXGIDevice> dxgi;
	CHECK(dev->QueryInterface(IID_PPV_ARGS(dxgi.GetAddressOf())));

	winrt::com_ptr<::IInspectable> inspectable;
	CHECK(CreateDirect3D11DeviceFromDXGIDevice(dxgi.Get(), inspectable.put()));

	*out = inspectable.as<wd3d::IDirect3DDevice>();
	return S_OK;
}

// ---------------------------------------------------------------- WGC item

static HRESULT CreateItemForWindow(HWND hwnd, wgc::GraphicsCaptureItem &item)
{
	auto factory = winrt::get_activation_factory<wgc::GraphicsCaptureItem,
						     ::IGraphicsCaptureItemInterop>();

	item = nullptr;
	HRESULT hr = factory->CreateForWindow(
		hwnd, winrt::guid_of<ABI::Windows::Graphics::Capture::IGraphicsCaptureItem>(),
		winrt::put_abi(item));
	return hr;
}

// ---------------------------------------------------------------- 保存 PNG

static HRESULT SaveTextureToPng(ID3D11Device *dev, ID3D11DeviceContext *ctx, ID3D11Texture2D *tex,
				const wchar_t *path)
{
	D3D11_TEXTURE2D_DESC desc = {};
	tex->GetDesc(&desc);
	desc.Usage = D3D11_USAGE_STAGING;
	desc.BindFlags = 0;
	desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
	desc.MiscFlags = 0;

	Microsoft::WRL::ComPtr<ID3D11Texture2D> staging;
	CHECK(dev->CreateTexture2D(&desc, nullptr, staging.GetAddressOf()));
	ctx->CopyResource(staging.Get(), tex);

	D3D11_MAPPED_SUBRESOURCE map = {};
	CHECK(ctx->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &map));

	Microsoft::WRL::ComPtr<IWICImagingFactory> wic;
	CHECK(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
			       IID_PPV_ARGS(wic.GetAddressOf())));

	Microsoft::WRL::ComPtr<IWICStream> stream;
	CHECK(wic->CreateStream(stream.GetAddressOf()));
	CHECK(stream->InitializeFromFilename(path, GENERIC_WRITE));

	Microsoft::WRL::ComPtr<IWICBitmapEncoder> encoder;
	CHECK(wic->CreateEncoder(GUID_ContainerFormatPng, nullptr, encoder.GetAddressOf()));
	CHECK(encoder->Initialize(stream.Get(), WICBitmapEncoderNoCache));

	Microsoft::WRL::ComPtr<IWICBitmapFrameEncode> frame;
	Microsoft::WRL::ComPtr<IPropertyBag2> props;
	CHECK(encoder->CreateNewFrame(frame.GetAddressOf(), props.GetAddressOf()));
	CHECK(frame->Initialize(props.Get()));

	CHECK(frame->SetSize(desc.Width, desc.Height));
	WICPixelFormatGUID fmt = GUID_WICPixelFormat32bppBGRA;
	CHECK(frame->SetPixelFormat(&fmt));

	// 逐行拷贝（map.RowPitch 通常不等于 width*4），并把 alpha 强制为 255，
	// 否则捕获到的 BGRA 表面 alpha 可能全 0，存的 PNG 会"看起来全透明"。
	std::vector<BYTE> buf(size_t(desc.Width) * desc.Height * 4);
	const auto *src = reinterpret_cast<const BYTE *>(map.pData);
	for (UINT y = 0; y < desc.Height; ++y) {
		const BYTE *srow = src + size_t(y) * map.RowPitch;
		BYTE *drow = buf.data() + size_t(y) * desc.Width * 4;
		memcpy(drow, srow, size_t(desc.Width) * 4);
		for (UINT x = 0; x < desc.Width; ++x)
			drow[x * 4 + 3] = 0xFF;
	}

	CHECK(frame->WritePixels(desc.Height, desc.Width * 4, (UINT)buf.size(), buf.data()));

	CHECK(frame->Commit());
	CHECK(encoder->Commit());

	ctx->Unmap(staging.Get(), 0);
	return S_OK;
}

// 简单的黑屏判定：统计非零像素比例
static double NonBlackRatio(ID3D11Device *dev, ID3D11DeviceContext *ctx, ID3D11Texture2D *tex)
{
	D3D11_TEXTURE2D_DESC desc = {};
	tex->GetDesc(&desc);
	desc.Usage = D3D11_USAGE_STAGING;
	desc.BindFlags = 0;
	desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
	desc.MiscFlags = 0;

	Microsoft::WRL::ComPtr<ID3D11Texture2D> staging;
	if (FAILED(dev->CreateTexture2D(&desc, nullptr, staging.GetAddressOf())))
		return -1.0;
	ctx->CopyResource(staging.Get(), tex);

	D3D11_MAPPED_SUBRESOURCE map = {};
	if (FAILED(ctx->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &map)))
		return -1.0;

	const auto *base = reinterpret_cast<const BYTE *>(map.pData);
	size_t total = 0, nonzero = 0;
	for (UINT y = 0; y < desc.Height; y += 7) {
		const BYTE *row = base + size_t(y) * map.RowPitch;
		for (UINT x = 0; x < desc.Width; x += 7) {
			const BYTE b = row[x * 4 + 0], g = row[x * 4 + 1], r = row[x * 4 + 2];
			++total;
			if (b > 6 || g > 6 || r > 6)
				++nonzero;
		}
	}
	ctx->Unmap(staging.Get(), 0);
	return total ? double(nonzero) / double(total) : -1.0;
}

// ---------------------------------------------------------------- main

int wmain(int argc, wchar_t **argv)
{
	/* 宽字符输出强制 UTF-8，避免重定向到文件时中文被当前代码页吃掉 */
	_setmode(_fileno(stdout), _O_U8TEXT);
	SetConsoleOutputCP(CP_UTF8);
	winrt::init_apartment(winrt::apartment_type::multi_threaded);
	CoInitializeEx(nullptr, COINIT_MULTITHREADED);

	bool client_area = false;
	HWND target = nullptr;

	for (int i = 1; i < argc; ++i) {
		std::wstring a = argv[i];
		if (a == L"--client") {
			client_area = true;
		} else if (a.rfind(L"0x", 0) == 0 || a.rfind(L"0X", 0) == 0) {
			target = reinterpret_cast<HWND>(wcstoull(a.c_str(), nullptr, 16));
		} else {
			target = reinterpret_cast<HWND>(wcstoull(a.c_str(), nullptr, 10));
		}
	}

	if (!target) {
		wprintf(L"未指定 HWND，按类名+标题查找 UIPlatform ...\n");
		target = FindTarget(L"Qt5158QWindowToolSaveBits", L"UIPlatform");
	}

	if (!target || !IsWindow(target)) {
		wprintf(L"[ERROR] 找不到目标窗口。请先启动游戏并让 UIPlatform 显示出来。\n");
		return 2;
	}

	wprintf(L"=== 1. 窗口信息 ===\n");
	DumpWindowInfo(target);

	if (!IsWindowVisible(target)) {
		wprintf(L"[WARN] 窗口不可见 —— WGC 极可能初始化失败（这是 WGC 的硬限制）\n\n");
	}
	if (IsIconic(target)) {
		wprintf(L"[WARN] 窗口已最小化 —— WGC 无法捕获\n\n");
	}

	// ---- D3D
	wprintf(L"=== 2. 创建 D3D11 设备 ===\n");
	ID3D11Device *dev = nullptr;
	ID3D11DeviceContext *ctx = nullptr;
	HRESULT hr = CreateD3DDevice(&dev, &ctx);
	if (FAILED(hr)) {
		wprintf(L"[FAIL] D3D11 设备创建失败 0x%08X\n", (unsigned)hr);
		return 1;
	}
	Microsoft::WRL::ComPtr<ID3D11Device> devRef(dev);
	Microsoft::WRL::ComPtr<ID3D11DeviceContext> ctxRef(ctx);
	wprintf(L"  OK\n\n");

	wd3d::IDirect3DDevice rtDevice{nullptr};
	hr = WrapD3DDevice(dev, &rtDevice);
	if (FAILED(hr)) {
		wprintf(L"[FAIL] WinRT 设备包装失败 0x%08X\n", (unsigned)hr);
		return 1;
	}

	// ---- WGC item
	wprintf(L"=== 3. CreateForWindow（关键步骤）===\n");
	wgc::GraphicsCaptureItem item{nullptr};
	hr = CreateItemForWindow(target, item);
	if (FAILED(hr)) {
		wprintf(L"[FAIL] CreateForWindow 失败: 0x%08X  %s\n", (unsigned)hr, HresultName(hr));
		wprintf(L"       → 说明 WGC 无法采集此窗口，需改用 BitBlt / PrintWindow 路线\n");
		return 1;
	}

	auto size = item.Size();
	wprintf(L"  OK  采集尺寸 = %dx%d\n", size.Width, size.Height);

	// ---- 帧池 + 会话
	wprintf(L"\n=== 4. 建立帧池与会话 ===\n");
	wgc::Direct3D11CaptureFramePool pool{nullptr};
	wgc::GraphicsCaptureSession session{nullptr};

	try {
		pool = wgc::Direct3D11CaptureFramePool::CreateFreeThreaded(
			rtDevice, wdx::DirectXPixelFormat::B8G8R8A8UIntNormalized, 2, size);
		session = pool.CreateCaptureSession(item);
		wprintf(L"  OK\n");
	} catch (winrt::hresult_error const &e) {
		wprintf(L"[FAIL] 帧池/会话创建失败: 0x%08X %s\n", (unsigned)e.code().value,
			e.message().c_str());
		return 1;
	}

	// 关闭黄框（Win11 21H2+）
	try {
		session.IsBorderRequired(false);
		wprintf(L"  已关闭捕获边框\n");
	} catch (...) {
		wprintf(L"  IsBorderRequired 不可用（系统版本较低，无妨）\n");
	}

	try {
		session.IsCursorCaptureEnabled(false);
	} catch (...) {
	}

	std::atomic<int> frame_count{0};
	Microsoft::WRL::ComPtr<ID3D11Texture2D> captured;
	HANDLE got_frame = CreateEventW(nullptr, TRUE, FALSE, nullptr);

	auto handler = pool.FrameArrived([&](wgc::Direct3D11CaptureFramePool const &sender,
					     winrt::Windows::Foundation::IInspectable const &) {
		auto frame = sender.TryGetNextFrame();
		if (!frame)
			return;

		if (!captured) {
			/* IDirect3DDxgiInterfaceAccess 声明在 ABI 命名空间里，
			   需要从 IDirect3DSurface 手工 QI 获取 */
			using DxgiAccess =
				::Windows::Graphics::DirectX::Direct3D11::IDirect3DDxgiInterfaceAccess;
			auto surface = frame.Surface();
			Microsoft::WRL::ComPtr<DxgiAccess> access;
			auto *unk = reinterpret_cast<::IUnknown *>(winrt::get_abi(surface));
			if (unk && SUCCEEDED(unk->QueryInterface(
					   IID_PPV_ARGS(access.GetAddressOf())))) {
				Microsoft::WRL::ComPtr<ID3D11Texture2D> tex;
				if (SUCCEEDED(access->GetInterface(
					    IID_PPV_ARGS(tex.GetAddressOf())))) {
					captured = tex;
					SetEvent(got_frame);
				}
			}
		}
		frame_count++;
	});

	wprintf(L"\n=== 5. 开始采集，等待首帧 ===\n");
	try {
		session.StartCapture();
	} catch (winrt::hresult_error const &e) {
		wprintf(L"[FAIL] StartCapture 失败: 0x%08X %s\n", (unsigned)e.code().value,
			e.message().c_str());
		return 1;
	}

	DWORD wait = WaitForSingleObject(got_frame, 5000);
	session.Close();

	if (wait != WAIT_OBJECT_0 || !captured) {
		wprintf(L"[FAIL] 5 秒内未收到任何帧（frame_count=%d）\n", frame_count.load());
		wprintf(L"       → 窗口可能不可见/被遮挡，或该窗口不产生 DWM 合成输出\n");
		return 1;
	}

	wprintf(L"  OK  收到帧 (frame_count=%d)\n", frame_count.load());

	double ratio = NonBlackRatio(dev, ctx, captured.Get());
	wprintf(L"\n=== 6. 黑屏判定 ===\n");
	wprintf(L"  非黑像素占比 = %.2f%%\n", ratio * 100.0);
	if (ratio >= 0.0 && ratio < 0.005) {
		wprintf(L"  [WARN] 画面接近全黑 —— 可能抓到了空表面\n");
	} else {
		wprintf(L"  [OK] 画面有内容\n");
	}

	wchar_t path[MAX_PATH] = {};
	GetCurrentDirectoryW(MAX_PATH, path);
	wcscat_s(path, L"\\wgc-frame.png");
	hr = SaveTextureToPng(dev, ctx, captured.Get(), path);
	if (FAILED(hr)) {
		wprintf(L"[FAIL] 保存 PNG 失败 0x%08X\n", (unsigned)hr);
	} else {
		wprintf(L"\n=== 7. 已保存首帧 ===\n  %s\n", path);
	}

	wprintf(L"\n结论：WGC 捕获链路%s。\n", ratio >= 0.005 ? L"可用" : L"可建立但输出可疑");
	return 0;
}
