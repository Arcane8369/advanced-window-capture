/*
 * Advanced Window Capture —— 插件入口（脚手架）
 *
 * 本文件当前只完成「能被 OBS 加载」的最小闭环，用于验证构建链路与模块 ABI。
 * 视频源注册、窗口枚举、采集后端将在后续阶段加入。
 *
 * 许可证：GPL-2.0-or-later
 *   BitBlt 后端将改编自 obs-studio 的 plugins/win-capture/dc-capture.c，
 *   该文件随 obs-studio 以 GPL-2.0（or later）分发，详见 README 与 docs/architecture.md。
 */

#include <obs-module.h>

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

bool obs_module_load(void)
{
	blog(LOG_INFO, "[awc] Advanced Window Capture 已加载（libobs %d.%d.%d）",
	     (int)(LIBOBS_API_VER >> 24 & 0xFF), (int)(LIBOBS_API_VER >> 16 & 0xFF),
	     (int)(LIBOBS_API_VER & 0xFF));

	/* TODO(阶段 3)：obs_register_source(&awc_source_info); */

	return true;
}

void obs_module_unload(void)
{
	blog(LOG_INFO, "[awc] Advanced Window Capture 已卸载");
}
