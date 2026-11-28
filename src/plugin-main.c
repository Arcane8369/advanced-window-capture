/*
 * Advanced Window Capture —— 插件入口
 *
 * 许可证：GPL-2.0-or-later
 */

#include <obs-module.h>

#include "awc-backend-wgc.h"

OBS_DECLARE_MODULE()
OBS_MODULE_USE_DEFAULT_LOCALE("awc-window-capture", "en-US")

MODULE_EXPORT const char *obs_module_name(void)
{
	return "Advanced Window Capture";
}

MODULE_EXPORT const char *obs_module_description(void)
{
	return "Advanced Window Capture - 支持 WS_EX_TOOLWINDOW 顶层窗口的窗口采集源";
}

extern struct obs_source_info awc_source_info;

bool obs_module_load(void)
{
	obs_register_source(&awc_source_info);

	blog(LOG_INFO, "[awc] Advanced Window Capture 已加载（libobs %d.%d.%d）",
	     (int)(LIBOBS_API_VER >> 24 & 0xFF), (int)(LIBOBS_API_VER >> 16 & 0xFF),
	     (int)(LIBOBS_API_VER & 0xFF));

	const bool wgc = awc_wgc_available();
	blog(LOG_INFO, "[awc] 采集后端: WGC=%s, BitBlt=可用", wgc ? "可用" : "不可用");

	return true;
}

void obs_module_unload(void)
{
	blog(LOG_INFO, "[awc] Advanced Window Capture 已卸载");
}
