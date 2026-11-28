/*
 * awc-audio.cpp —— 进程回环音频采集实现
 *
 * 为什么必须自己实现：原生 wasapi_process_output_capture 只接受
 * "title:class:exe" 字符串，内部用 ms_find_window() 定位窗口，
 * 而 ms_find_window 会过滤 WS_EX_TOOLWINDOW —— 正是我们要采的那类窗口。
 * 因此无法通过配置让原生音频源工作，只能按 PID 直接走进程回环。
 *
 * 许可证：GPL-2.0-or-later
 */

#include "awc-audio.h"

#include <util/platform.h>

#include <windows.h>
#include <mmdeviceapi.h>
#include <audioclient.h>
#include <audioclientactivationparams.h>
#include <propsys.h>

#include <wrl/client.h>
#include <wrl/implements.h>

#include <atomic>
#include <cmath>
#include <vector>

using Microsoft::WRL::ComPtr;

/* KSDATAFORMAT_SUBTYPE_IEEE_FLOAT = {00000003-0000-0010-8000-00AA00389B71}
 * 这里手写 GUID，避免引入 ksmedia.h 带来的 GUID 链接问题 */
static const GUID AWC_SUBTYPE_FLOAT = {0x00000003, 0x0000, 0x0010,
				       {0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71}};

/* 与原生一致：5 秒缓冲 */
#define AWC_BUFFER_TIME_100NS (5 * 10000000LL)

struct awc_audio {
	obs_weak_source_t *target;
	DWORD pid;
	HANDLE thread;
	HANDLE quit_evt;
	std::atomic<bool> alive{true};
	std::atomic<bool> running{false};
	std::atomic<float> peak{0.0f};
	std::atomic<long> last_error{0};
};

/* ------------------------------------------------------------ 格式换算 */

/* OBS 33 的 speaker_layout 只有 UNKNOWN/MONO/STEREO/2POINT1/4POINT0/4POINT1/
 * 5POINT1/7POINT1 八种（7POINT1 显式为 8，中间有空洞）。 */
static WORD channel_count(enum speaker_layout layout)
{
	switch (layout) {
	case SPEAKERS_MONO:
		return 1;
	case SPEAKERS_STEREO:
		return 2;
	case SPEAKERS_2POINT1:
		return 3;
	case SPEAKERS_4POINT0:
		return 4;
	case SPEAKERS_4POINT1:
		return 5;
	case SPEAKERS_5POINT1:
		return 6;
	case SPEAKERS_7POINT1:
		return 8;
	default:
		return 2;
	}
}

static DWORD channel_mask(enum speaker_layout layout)
{
	switch (layout) {
	case SPEAKERS_MONO:
		return SPEAKER_FRONT_CENTER;
	case SPEAKERS_STEREO:
		return SPEAKER_FRONT_LEFT | SPEAKER_FRONT_RIGHT;
	case SPEAKERS_2POINT1:
		return SPEAKER_FRONT_LEFT | SPEAKER_FRONT_RIGHT | SPEAKER_LOW_FREQUENCY;
	case SPEAKERS_4POINT0:
		return SPEAKER_FRONT_LEFT | SPEAKER_FRONT_RIGHT | SPEAKER_FRONT_CENTER |
		       SPEAKER_BACK_CENTER;
	case SPEAKERS_4POINT1:
		return SPEAKER_FRONT_LEFT | SPEAKER_FRONT_RIGHT | SPEAKER_FRONT_CENTER |
		       SPEAKER_LOW_FREQUENCY | SPEAKER_BACK_CENTER;
	case SPEAKERS_5POINT1:
		return SPEAKER_FRONT_LEFT | SPEAKER_FRONT_RIGHT | SPEAKER_FRONT_CENTER |
		       SPEAKER_LOW_FREQUENCY | SPEAKER_BACK_LEFT | SPEAKER_BACK_RIGHT;
	case SPEAKERS_7POINT1:
		return SPEAKER_FRONT_LEFT | SPEAKER_FRONT_RIGHT | SPEAKER_FRONT_CENTER |
		       SPEAKER_LOW_FREQUENCY | SPEAKER_BACK_LEFT | SPEAKER_BACK_RIGHT |
		       SPEAKER_SIDE_LEFT | SPEAKER_SIDE_RIGHT;
	default:
		return SPEAKER_FRONT_LEFT | SPEAKER_FRONT_RIGHT;
	}
}

/* ------------------------------------------------------------ 激活回调 */

class ActivationHandler
	: public Microsoft::WRL::RuntimeClass<Microsoft::WRL::RuntimeClassFlags<
						      Microsoft::WRL::ClassicCom>,
					      Microsoft::WRL::FtmBase,
					      IActivateAudioInterfaceCompletionHandler> {
public:
	ActivationHandler() { signal_ = CreateEventW(nullptr, FALSE, FALSE, nullptr); }

	~ActivationHandler()
	{
		if (signal_)
			CloseHandle(signal_);
	}

	HRESULT WaitResult(IAudioClient **client)
	{
		if (!signal_)
			return E_FAIL;
		WaitForSingleObject(signal_, INFINITE);
		*client = raw_;
		return result_;
	}

	HRESULT STDMETHODCALLTYPE
	ActivateCompleted(IActivateAudioInterfaceAsyncOperation *op) override
	{
		HRESULT hr_op = E_FAIL;
		IUnknown *unknown = nullptr;
		HRESULT hr_act = E_FAIL;

		hr_op = op->GetActivateResult(&hr_act, &unknown);
		result_ = SUCCEEDED(hr_op) ? hr_act : hr_op;

		if (SUCCEEDED(result_))
			result_ = unknown->QueryInterface(__uuidof(IAudioClient),
							  reinterpret_cast<void **>(&raw_));

		if (unknown)
			unknown->Release();

		SetEvent(signal_);
		return result_;
	}

private:
	HANDLE signal_ = nullptr;
	IAudioClient *raw_ = nullptr;
	HRESULT result_ = E_FAIL;
};

/* ------------------------------------------------------------ 会话 */

static bool process_alive(DWORD pid)
{
	HANDLE h = OpenProcess(SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
	if (!h)
		return false;
	const DWORD rc = WaitForSingleObject(h, 0);
	CloseHandle(h);
	return rc == WAIT_TIMEOUT;
}

/* 一次完整的采集会话；返回 false 表示需要重建 */
static bool run_session(awc_audio *a)
{
	struct obs_audio_info oai = {};
	obs_get_audio_info(&oai);

	const WORD channels = channel_count(oai.speakers);
	const DWORD rate = oai.samples_per_sec ? oai.samples_per_sec : 48000;

	WAVEFORMATEXTENSIBLE wf = {};
	wf.Format.wFormatTag = WAVE_FORMAT_EXTENSIBLE;
	wf.Format.nChannels = channels;
	wf.Format.nSamplesPerSec = rate;
	wf.Format.wBitsPerSample = 32;
	wf.Format.nBlockAlign = (WORD)(channels * 4);
	wf.Format.nAvgBytesPerSec = rate * wf.Format.nBlockAlign;
	wf.Format.cbSize = sizeof(WAVEFORMATEXTENSIBLE) - sizeof(WAVEFORMATEX);
	wf.Samples.wValidBitsPerSample = 32;
	wf.dwChannelMask = channel_mask(oai.speakers);
	wf.SubFormat = AWC_SUBTYPE_FLOAT;

	AUDIOCLIENT_ACTIVATION_PARAMS params = {};
	params.ActivationType = AUDIOCLIENT_ACTIVATION_TYPE_PROCESS_LOOPBACK;
	params.ProcessLoopbackParams.TargetProcessId = a->pid;
	params.ProcessLoopbackParams.ProcessLoopbackMode =
		PROCESS_LOOPBACK_MODE_INCLUDE_TARGET_PROCESS_TREE;

	PROPVARIANT pv = {};
	pv.vt = VT_BLOB;
	pv.blob.cbSize = sizeof(params);
	pv.blob.pBlobData = reinterpret_cast<BYTE *>(&params);

	ComPtr<ActivationHandler> handler = Microsoft::WRL::Make<ActivationHandler>();
	if (!handler) {
		blog(LOG_ERROR, "[awc-audio] 无法创建激活回调");
		return false;
	}

	ComPtr<IActivateAudioInterfaceAsyncOperation> op;
	HRESULT hr = ActivateAudioInterfaceAsync(VIRTUAL_AUDIO_DEVICE_PROCESS_LOOPBACK,
						 __uuidof(IAudioClient), &pv, handler.Get(), &op);
	if (FAILED(hr)) {
		a->last_error.store(hr);
		blog(LOG_ERROR, "[awc-audio] ActivateAudioInterfaceAsync 失败: 0x%08lX",
		     (unsigned long)hr);
		return false;
	}

	ComPtr<IAudioClient> client;
	hr = handler->WaitResult(client.GetAddressOf());
	if (FAILED(hr) || !client) {
		a->last_error.store(hr);
		blog(LOG_ERROR, "[awc-audio] 进程回环激活失败: 0x%08lX（pid=%lu）",
		     (unsigned long)hr, (unsigned long)a->pid);
		return false;
	}

	const DWORD flags = AUDCLNT_STREAMFLAGS_LOOPBACK | AUDCLNT_STREAMFLAGS_EVENTCALLBACK;
	hr = client->Initialize(AUDCLNT_SHAREMODE_SHARED, flags, AWC_BUFFER_TIME_100NS, 0,
				(WAVEFORMATEX *)&wf, nullptr);
	if (FAILED(hr)) {
		a->last_error.store(hr);
		blog(LOG_ERROR, "[awc-audio] IAudioClient::Initialize 失败: 0x%08lX",
		     (unsigned long)hr);
		return false;
	}

	HANDLE frame_evt = CreateEventW(nullptr, FALSE, FALSE, nullptr);
	if (!frame_evt) {
		blog(LOG_ERROR, "[awc-audio] 创建帧事件失败");
		return false;
	}

	ComPtr<IAudioCaptureClient> capture;
	hr = client->SetEventHandle(frame_evt);
	if (SUCCEEDED(hr))
		hr = client->GetService(IID_PPV_ARGS(capture.GetAddressOf()));
	if (SUCCEEDED(hr))
		hr = client->Start();
	if (FAILED(hr) || !capture) {
		a->last_error.store(hr);
		blog(LOG_ERROR, "[awc-audio] 启动采集失败: 0x%08lX", (unsigned long)hr);
		CloseHandle(frame_evt);
		return false;
	}

	blog(LOG_INFO, "[awc-audio] 进程回环已建立: pid=%lu, %u Hz, %u 声道, 缓冲 %.0fs",
	     (unsigned long)a->pid, (unsigned)rate, (unsigned)channels,
	     (double)AWC_BUFFER_TIME_100NS / 10000000.0);

	a->running.store(true);
	a->last_error.store(0);

	std::vector<float> silence((size_t)channels * 4096, 0.0f);
	bool announced = false;
	int idle_loops = 0;
	uint64_t total_frames = 0;
	uint64_t last_stat_ns = os_gettime_ns();

	while (a->alive.load()) {
		HANDLE waits[2] = {a->quit_evt, frame_evt};
		const DWORD w = WaitForMultipleObjects(2, waits, FALSE, 500);
		if (w == WAIT_OBJECT_0)
			break; /* quit */

		if (w == WAIT_TIMEOUT) {
			/* 长时间无数据：确认目标进程是否还在 */
			if (++idle_loops >= 4) {
				idle_loops = 0;
				if (!process_alive(a->pid)) {
					blog(LOG_INFO, "[awc-audio] 目标进程 %lu 已退出",
					     (unsigned long)a->pid);
					break;
				}
			}
			continue;
		}

		UINT32 packet = 0;
		while (SUCCEEDED(capture->GetNextPacketSize(&packet)) && packet > 0) {
			BYTE *data = nullptr;
			UINT32 frames = 0;
			DWORD buf_flags = 0;
			UINT64 ts = 0;
			UINT64 qpc = 0;

			hr = capture->GetBuffer(&data, &frames, &buf_flags, &ts, &qpc);
			if (FAILED(hr))
				break;

			if (frames > 0) {
				const size_t samples = (size_t)frames * channels;
				if (silence.size() < samples)
					silence.resize(samples);

				const BYTE *src_bytes = data;
				if (buf_flags & AUDCLNT_BUFFERFLAGS_SILENT) {
					src_bytes =
						reinterpret_cast<const BYTE *>(silence.data());
				}

				const float *src = reinterpret_cast<const float *>(src_bytes);
				float peak = 0.0f;
				for (size_t i = 0; i < samples; ++i) {
					const float v = std::fabs(src[i]);
					if (v > peak)
						peak = v;
				}
				a->peak.store(peak);

				if (!announced && peak > 0.0005f) {
					announced = true;
					blog(LOG_INFO,
					     "[awc-audio] 已收到有声数据: 首帧峰值 %.3f（%u 帧）",
					     (double)peak, (unsigned)frames);
				}

				total_frames += frames;
				const uint64_t now_ns = os_gettime_ns();
				if (now_ns - last_stat_ns > 5000000000ULL) {
					last_stat_ns = now_ns;
					blog(LOG_INFO,
					     "[awc-audio] 运行中: 累计 %llu 帧, 当前峰值 %.4f",
					     (unsigned long long)total_frames, (double)peak);
				}

				obs_source_t *owner = obs_weak_source_get_source(a->target);
				if (owner) {
					struct obs_source_audio out = {};
					out.data[0] = reinterpret_cast<const uint8_t *>(src);
					out.frames = frames;
					out.speakers = oai.speakers;
					out.format = AUDIO_FORMAT_FLOAT;
					out.samples_per_sec = rate;
					out.timestamp = ts ? (ts * 100) : os_gettime_ns();

					obs_source_output_audio(owner, &out);
					obs_source_release(owner);
				}
			}

			capture->ReleaseBuffer(frames);
			idle_loops = 0;
		}
	}

	a->running.store(false);
	a->peak.store(0.0f);
	client->Stop();
	CloseHandle(frame_evt);
	return false;
}

static DWORD WINAPI audio_thread(LPVOID param)
{
	awc_audio *a = static_cast<awc_audio *>(param);

	const HRESULT co = CoInitializeEx(nullptr, COINIT_MULTITHREADED);

	while (a->alive.load()) {
		run_session(a);

		if (!a->alive.load())
			break;

		/* 会话断开：等待 2 秒后重建，期间响应退出 */
		if (WaitForSingleObject(a->quit_evt, 2000) == WAIT_OBJECT_0)
			break;
	}

	if (SUCCEEDED(co))
		CoUninitialize();
	return 0;
}

/* ------------------------------------------------------------ 对外接口 */

extern "C" awc_audio_t *awc_audio_start(obs_source_t *owner, unsigned long pid)
{
	if (!owner || !pid)
		return nullptr;

	awc_audio *a = new (std::nothrow) awc_audio();
	if (!a)
		return nullptr;

	a->target = obs_source_get_weak_source(owner);
	a->pid = (DWORD)pid;
	a->quit_evt = CreateEventW(nullptr, TRUE, FALSE, nullptr);
	if (!a->quit_evt) {
		obs_weak_source_release(a->target);
		delete a;
		return nullptr;
	}

	a->thread = CreateThread(nullptr, 0, audio_thread, a, 0, nullptr);
	if (!a->thread) {
		CloseHandle(a->quit_evt);
		obs_weak_source_release(a->target);
		delete a;
		return nullptr;
	}

	blog(LOG_INFO, "[awc-audio] 启动进程回环: pid=%lu", (unsigned long)pid);
	return a;
}

extern "C" void awc_audio_stop(awc_audio_t *a)
{
	if (!a)
		return;

	a->alive.store(false);
	SetEvent(a->quit_evt);
	if (a->thread) {
		WaitForSingleObject(a->thread, 5000);
		CloseHandle(a->thread);
	}
	CloseHandle(a->quit_evt);
	obs_weak_source_release(a->target);

	blog(LOG_INFO, "[awc-audio] 已停止（pid=%lu）", (unsigned long)a->pid);
	delete a;
}

extern "C" unsigned long awc_audio_pid(awc_audio_t *a) { return a ? a->pid : 0; }

extern "C" bool awc_audio_running(awc_audio_t *a) { return a && a->running.load(); }

extern "C" float awc_audio_peak(awc_audio_t *a) { return a ? a->peak.load() : 0.0f; }
