/*
 * awc-enum.h —— 窗口枚举与过滤
 *
 * 与 OBS 原生的区别只有一处：原生 window-helpers.c 的 check_window_valid()
 * 把 WS_EX_TOOLWINDOW 硬编码为"一律拒绝"，本模块把它变成可配置项。
 *
 * 本文件不依赖 libobs，只用 Win32 API，因此可以独立编译成测试程序。
 *
 * 许可证：GPL-2.0-or-later
 */

#pragma once

#include <windows.h>
#include <stdbool.h>
#include <stddef.h>

#define AWC_MAX_TITLE 256
#define AWC_MAX_CLASS 128
#define AWC_MAX_EXE   64
#define AWC_MAX_WINDOWS 512

/* 窗口层级判定结果 —— 注意不能用 GetParent() 区分顶层与 Owner 附属窗口，
   因为非 WS_CHILD 窗口的 GetParent() 返回的就是 Owner。 */
enum awc_window_kind {
	AWC_KIND_TOPLEVEL, /* 顶层，无 Owner */
	AWC_KIND_OWNED,    /* 顶层，带 Owner（UIPlatform 属于此类） */
	AWC_KIND_CHILD,    /* 真子窗口（WS_CHILD） */
};

struct awc_filter {
	/* MVP 只开放这一项。其余字段保留，将来放开时不必改调用点。 */
	bool allow_tool_window; /* 默认 true —— 本插件存在的前提 */

	bool allow_child;     /* 默认 false */
	bool allow_invisible; /* 默认 false */
	bool allow_minimized; /* 默认 false */
	bool allow_cloaked;   /* 默认 false */

	int min_size; /* 排除小于此边长的幽灵窗口，默认 8 */
};

struct awc_window {
	HWND hwnd;
	DWORD pid;
	wchar_t title[AWC_MAX_TITLE];
	wchar_t cls[AWC_MAX_CLASS];
	wchar_t exe[AWC_MAX_EXE];
	LONG_PTR style;
	LONG_PTR exstyle;
	bool visible;
	bool iconic;
	int cloaked; /* DWMWA_CLOAKED，-1 表示查询失败 */
	RECT rect;
	enum awc_window_kind kind;
};

/* 填充默认过滤条件（allow_tool_window = true，其余 false，min_size = 8） */
void awc_filter_defaults(struct awc_filter *f);

/* 判定单个窗口是否通过过滤。用结构体而不是 HWND，避免重复查询。 */
bool awc_window_allowed(const struct awc_window *w, const struct awc_filter *f);

/* 枚举所有通过过滤的窗口，返回写入 out 的条目数（最多 max 个）。 */
size_t awc_enumerate(const struct awc_filter *f, struct awc_window *out, size_t max);

/* 取单个窗口的完整信息。失败返回 false。 */
bool awc_get_window_info(HWND hwnd, struct awc_window *out);

/* 层级判定。 */
enum awc_window_kind awc_classify(HWND hwnd);

/* 复刻 OBS 原生 check_window_valid() 的判定，仅用于对照测试与诊断。 */
bool awc_native_check_window_valid(HWND hwnd);

/* 取窗口尺寸的物理像素值（考虑 DPI 感知差异时以 DWM 帧边界为准）。 */
bool awc_get_dwm_frame_bounds(HWND hwnd, RECT *out);
