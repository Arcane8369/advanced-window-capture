/*
 * awc-backend-wgc.h —— Windows Graphics Capture 后端
 *
 * 实现方式：动态加载 OBS 自带的 libobs-winrt.dll，取与 OBS 原生 window-capture
 * 完全相同的 10 个函数。不复制 WGC 实现，不引入 C++/WinRT 依赖。
 *
 * 注意：winrt_initialize / winrt_capture_thread_start 等由 libobs 核心负责调用
 * （见 libobs/obs-video.c），本模块不得重复调用，否则会重复初始化 WinRT 线程。
 *
 * 许可证：GPL-2.0-or-later
 */

#pragma once

#include <windows.h>
#include <stdbool.h>
#include <stdint.h>

struct awc_wgc;

/* libobs-winrt.dll 是否可用（不可用则 WGC 后端整体不可用） */
bool awc_wgc_available(void);

/* 光标开关是否受支持 */
bool awc_wgc_cursor_supported(void);

/* 建立采集。失败返回 NULL（详细 HRESULT 由 libobs-winrt 写入 OBS 日志）。 */
struct awc_wgc *awc_wgc_open(HWND hwnd, bool cursor, bool client_area, bool force_sdr);

void awc_wgc_close(struct awc_wgc *cap);

/* 会话是否仍有效。注意：不代表"有新帧"，WGC 是变化驱动的。 */
bool awc_wgc_active(const struct awc_wgc *cap);

void awc_wgc_render(struct awc_wgc *cap);

uint32_t awc_wgc_width(const struct awc_wgc *cap);
uint32_t awc_wgc_height(const struct awc_wgc *cap);

bool awc_wgc_show_cursor(struct awc_wgc *cap, bool show);

/* 返回 enum gs_color_space 的整数值（避免头文件依赖） */
int awc_wgc_color_space(const struct awc_wgc *cap);
