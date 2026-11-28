/*
 * awc-enum.c —— 窗口枚举与过滤实现
 *
 * 许可证：GPL-2.0-or-later
 */

#include "awc-enum.h"

#include <dwmapi.h>
#include <psapi.h>

#pragma comment(lib, "dwmapi.lib")

/* DWMWA_CLOAKED */
#define AWC_DWMWA_CLOAKED 14
/* DWMWA_EXTENDED_FRAME_BOUNDS */
#define AWC_DWMWA_EXTENDED_FRAME_BOUNDS 9

void awc_filter_defaults(struct awc_filter *f)
{
	if (!f)
		return;

	f->allow_tool_window = true;
	f->allow_child = false;
	f->allow_invisible = false;
	f->allow_minimized = false;
	f->allow_cloaked = false;
	f->min_size = 8;
}

enum awc_window_kind awc_classify(HWND hwnd)
{
	LONG_PTR style = GetWindowLongPtrW(hwnd, GWL_STYLE);

	if (style & WS_CHILD)
		return AWC_KIND_CHILD;

	/* 注意：非 CHILD 窗口的 GetParent() 返回 Owner，不能用来判父子。
	   这里只看 GW_OWNER 判断是否为附属窗口。 */
	if (GetWindow(hwnd, GW_OWNER) != NULL)
		return AWC_KIND_OWNED;

	return AWC_KIND_TOPLEVEL;
}

static int get_cloaked(HWND hwnd)
{
	int cloaked = -1;
	if (SUCCEEDED(DwmGetWindowAttribute(hwnd, AWC_DWMWA_CLOAKED, &cloaked, sizeof(cloaked))))
		return cloaked;
	return -1;
}

bool awc_get_dwm_frame_bounds(HWND hwnd, RECT *out)
{
	RECT r;
	if (SUCCEEDED(DwmGetWindowAttribute(hwnd, AWC_DWMWA_EXTENDED_FRAME_BOUNDS, &r, sizeof(r)))) {
		*out = r;
		return true;
	}
	return GetWindowRect(hwnd, out) != FALSE;
}

/* 取进程可执行文件名（不含路径）。失败时写入空串。 */
static void get_exe_name(DWORD pid, wchar_t *dst, size_t dst_count)
{
	dst[0] = L'\0';
	if (dst_count == 0)
		return;

	HANDLE proc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
	if (!proc) {
		/* SYSTEM 进程等可能拒绝访问，退回 Psapi 路径 */
		HMODULE mods[1];
		DWORD needed = 0;
		HANDLE snap = OpenProcess(PROCESS_QUERY_INFORMATION | PROCESS_VM_READ, FALSE, pid);
		if (snap) {
			if (EnumProcessModules(snap, mods, sizeof(mods), &needed) && needed >= sizeof(HMODULE)) {
				wchar_t full[MAX_PATH] = {0};
				if (GetModuleBaseNameW(snap, mods[0], full, MAX_PATH)) {
					wcsncpy_s(dst, dst_count, full, _TRUNCATE);
				}
			}
			CloseHandle(snap);
		}
		return;
	}

	wchar_t full[MAX_PATH] = {0};
	DWORD size = (DWORD)(sizeof(full) / sizeof(full[0]));
	if (QueryFullProcessImageNameW(proc, 0, full, &size)) {
		const wchar_t *base = wcsrchr(full, L'\\');
		base = base ? base + 1 : full;
		wcsncpy_s(dst, dst_count, base, _TRUNCATE);
	}
	CloseHandle(proc);
}

bool awc_get_window_info(HWND hwnd, struct awc_window *out)
{
	if (!hwnd || !IsWindow(hwnd) || !out)
		return false;

	RtlZeroMemory(out, sizeof(*out));
	out->hwnd = hwnd;

	GetWindowThreadProcessId(hwnd, &out->pid);
	GetWindowTextW(hwnd, out->title, AWC_MAX_TITLE);
	GetClassNameW(hwnd, out->cls, AWC_MAX_CLASS);
	get_exe_name(out->pid, out->exe, AWC_MAX_EXE);

	out->style = GetWindowLongPtrW(hwnd, GWL_STYLE);
	out->exstyle = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
	out->visible = IsWindowVisible(hwnd) != FALSE;
	out->iconic = IsIconic(hwnd) != FALSE;
	out->cloaked = get_cloaked(hwnd);
	out->kind = awc_classify(hwnd);

	if (!GetWindowRect(hwnd, &out->rect))
		RtlZeroMemory(&out->rect, sizeof(out->rect));

	return true;
}

bool awc_native_check_window_valid(HWND hwnd)
{
	/* 逐行对应 OBS 33.0.1 libobs/util/windows/window-helpers.c:292-312 */
	RECT rect;
	DWORD styles, ex_styles;

	if (!IsWindowVisible(hwnd) || IsIconic(hwnd))
		return false;

	GetClientRect(hwnd, &rect);
	styles = (DWORD)GetWindowLongPtr(hwnd, GWL_STYLE);
	ex_styles = (DWORD)GetWindowLongPtr(hwnd, GWL_EXSTYLE);

	if (ex_styles & WS_EX_TOOLWINDOW)
		return false;
	if (styles & WS_CHILD)
		return false;
	if (rect.bottom == 0 || rect.right == 0)
		return false;

	return true;
}

bool awc_window_allowed(const struct awc_window *w, const struct awc_filter *f)
{
	if (!w || !f)
		return false;

	/* 1. 子窗口 */
	if (w->kind == AWC_KIND_CHILD && !f->allow_child)
		return false;

	/* 2. Tool Window —— 原生在此处一律拒绝，我们按配置放行 */
	if ((w->exstyle & WS_EX_TOOLWINDOW) && !f->allow_tool_window)
		return false;

	/* 3. 可见性 */
	if (!w->visible && !f->allow_invisible)
		return false;

	/* 4. 最小化 */
	if (w->iconic && !f->allow_minimized)
		return false;

	/* 5. DWM 隐藏（UWP 挂起、虚拟桌面） */
	if (w->cloaked > 0 && !f->allow_cloaked)
		return false;

	/* 6. 尺寸：排除 1x1 / 0x0 幽灵窗口 */
	const long w_px = w->rect.right - w->rect.left;
	const long h_px = w->rect.bottom - w->rect.top;
	if (w_px < f->min_size || h_px < f->min_size)
		return false;

	return true;
}

/* ------------------------------------------------------------------ 枚举 */

struct enum_ctx {
	const struct awc_filter *filter;
	struct awc_window *out;
	size_t max;
	size_t count;
	DWORD self_pid;
};

static BOOL CALLBACK enum_proc(HWND hwnd, LPARAM lparam)
{
	struct enum_ctx *ctx = (struct enum_ctx *)lparam;

	if (ctx->count >= ctx->max)
		return FALSE; /* 提前结束 */

	/* 子窗口不会被 EnumWindows 枚举到，这里只需处理顶层窗口 */
	struct awc_window w;
	if (!awc_get_window_info(hwnd, &w))
		return TRUE;

	/* 排除自身进程窗口，避免列表里出现 OBS 自己 */
	if (w.pid == ctx->self_pid)
		return TRUE;

	if (!awc_window_allowed(&w, ctx->filter))
		return TRUE;

	ctx->out[ctx->count++] = w;
	return TRUE;
}

size_t awc_enumerate(const struct awc_filter *f, struct awc_window *out, size_t max)
{
	if (!f || !out || max == 0)
		return 0;

	struct enum_ctx ctx;
	RtlZeroMemory(&ctx, sizeof(ctx));
	ctx.filter = f;
	ctx.out = out;
	ctx.max = max;
	ctx.self_pid = GetCurrentProcessId();

	EnumWindows(enum_proc, (LPARAM)&ctx);
	return ctx.count;
}
