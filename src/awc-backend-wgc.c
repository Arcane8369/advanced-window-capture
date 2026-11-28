/*
 * awc-backend-wgc.c —— Windows Graphics Capture 后端实现
 *
 * 许可证：GPL-2.0-or-later
 */

#include "awc-backend-wgc.h"

#include <obs-module.h>
#include <util/platform.h>

#define AWC_WGC_MODULE "libobs-winrt"

/* 与 plugins/win-capture/window-capture.c 的函数指针表保持一致 */
typedef BOOL (*PFN_supported)(void);
typedef BOOL (*PFN_cursor_supported)(void);
typedef struct winrt_capture *(*PFN_init_window)(BOOL cursor, HWND window, BOOL client_area,
						 BOOL force_sdr);
typedef void (*PFN_free)(struct winrt_capture *capture);
typedef BOOL (*PFN_active)(const struct winrt_capture *capture);
typedef BOOL (*PFN_show_cursor)(struct winrt_capture *capture, BOOL visible);
typedef int (*PFN_get_color_space)(const struct winrt_capture *capture);
typedef void (*PFN_render)(struct winrt_capture *capture);
typedef uint32_t (*PFN_width)(const struct winrt_capture *capture);
typedef uint32_t (*PFN_height)(const struct winrt_capture *capture);

struct wgc_exports {
	PFN_supported winrt_capture_supported;
	PFN_cursor_supported winrt_capture_cursor_toggle_supported;
	PFN_init_window winrt_capture_init_window;
	PFN_free winrt_capture_free;
	PFN_active winrt_capture_active;
	PFN_show_cursor winrt_capture_show_cursor;
	PFN_get_color_space winrt_capture_get_color_space;
	PFN_render winrt_capture_render;
	PFN_width winrt_capture_width;
	PFN_height winrt_capture_height;
};

struct awc_wgc {
	struct winrt_capture *cap;
};

static struct wgc_exports g_exports;
static bool g_loaded = false;
static bool g_tried = false;

/* ---------------------------------------------------------------- 加载 */

#define LOAD_SYM(name)                                                             \
	do {                                                                       \
		g_exports.name = (void *)os_dlsym(g_module, #name);                \
		if (!g_exports.name) {                                             \
			blog(LOG_ERROR, "[awc] %s 缺少导出 %s", AWC_WGC_MODULE, #name); \
			ok = false;                                                \
		}                                                                  \
	} while (0)

static bool ensure_loaded(void)
{
	if (g_tried)
		return g_loaded;

	g_tried = true;

	/* 小写名：os_dlopen 会自动补 .dll 并按 OBS 的搜索路径解析 */
	void *module = os_dlopen(AWC_WGC_MODULE);
	if (!module) {
		blog(LOG_WARNING,
		     "[awc] 无法加载 %s.dll —— WGC 后端不可用，将只能使用 BitBlt。"
		     "（该 DLL 应随 OBS 一起分发在 bin/64bit 下）",
		     AWC_WGC_MODULE);
		return false;
	}

	void *g_module = module;
	bool ok = true;
	LOAD_SYM(winrt_capture_supported);
	LOAD_SYM(winrt_capture_cursor_toggle_supported);
	LOAD_SYM(winrt_capture_init_window);
	LOAD_SYM(winrt_capture_free);
	LOAD_SYM(winrt_capture_active);
	LOAD_SYM(winrt_capture_show_cursor);
	LOAD_SYM(winrt_capture_get_color_space);
	LOAD_SYM(winrt_capture_render);
	LOAD_SYM(winrt_capture_width);
	LOAD_SYM(winrt_capture_height);

	if (!ok) {
		os_dlclose(module);
		return false;
	}

	g_loaded = true;
	return true;
}

bool awc_wgc_available(void)
{
	if (!ensure_loaded())
		return false;
	return g_exports.winrt_capture_supported() != FALSE;
}

bool awc_wgc_cursor_supported(void)
{
	if (!ensure_loaded())
		return false;
	return g_exports.winrt_capture_cursor_toggle_supported() != FALSE;
}

/* ---------------------------------------------------------------- 采集 */

struct awc_wgc *awc_wgc_open(HWND hwnd, bool cursor, bool client_area, bool force_sdr)
{
	if (!hwnd || !ensure_loaded())
		return NULL;

	struct winrt_capture *cap =
		g_exports.winrt_capture_init_window(cursor ? TRUE : FALSE, hwnd, client_area ? TRUE : FALSE,
				      force_sdr ? TRUE : FALSE);
	if (!cap)
		return NULL;

	struct awc_wgc *w = bzalloc(sizeof(*w));
	w->cap = cap;
	return w;
}

void awc_wgc_close(struct awc_wgc *w)
{
	if (!w)
		return;

	if (w->cap && g_loaded)
		g_exports.winrt_capture_free(w->cap);
	bfree(w);
}

bool awc_wgc_active(const struct awc_wgc *w)
{
	if (!w || !w->cap || !g_loaded)
		return false;
	return g_exports.winrt_capture_active(w->cap) != FALSE;
}

void awc_wgc_render(struct awc_wgc *w)
{
	if (!w || !w->cap || !g_loaded)
		return;
	g_exports.winrt_capture_render(w->cap);
}

uint32_t awc_wgc_width(const struct awc_wgc *w)
{
	if (!w || !w->cap || !g_loaded)
		return 0;
	return g_exports.winrt_capture_width(w->cap);
}

uint32_t awc_wgc_height(const struct awc_wgc *w)
{
	if (!w || !w->cap || !g_loaded)
		return 0;
	return g_exports.winrt_capture_height(w->cap);
}

bool awc_wgc_show_cursor(struct awc_wgc *w, bool show)
{
	if (!w || !w->cap || !g_loaded)
		return false;
	return g_exports.winrt_capture_show_cursor(w->cap, show ? TRUE : FALSE) != FALSE;
}

int awc_wgc_color_space(const struct awc_wgc *w)
{
	if (!w || !w->cap || !g_loaded)
		return 0; /* GS_CS_SRGB */
	return g_exports.winrt_capture_get_color_space(w->cap);
}
