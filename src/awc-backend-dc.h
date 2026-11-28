/*
 * awc-backend-dc.h —— BitBlt 采集后端
 *
 * 适用于不适合/无法使用 WGC 的场景（例如某些通过 GDI 绘制的窗口）。
 * 只截取客户区，与 OBS 原生 BitBlt 语义一致。
 *
 * 许可证：GPL-2.0-or-later
 */

#pragma once

#include <windows.h>
#include <stdbool.h>
#include <stdint.h>

struct awc_dc;

/* 建立采集。width/height 为客户区尺寸。需在 graphics 上下文中调用。 */
struct awc_dc *awc_dc_open(HWND hwnd, uint32_t width, uint32_t height, bool compatibility);

/* 释放。需在 graphics 上下文中调用。 */
void awc_dc_close(struct awc_dc *dc);

/* 抓一帧到纹理。返回 false 表示本次抓取失败（不代表后续一定失败）。 */
bool awc_dc_capture(struct awc_dc *dc);

/* 渲染到当前帧缓冲。 */
void awc_dc_render(struct awc_dc *dc);

uint32_t awc_dc_width(const struct awc_dc *dc);
uint32_t awc_dc_height(const struct awc_dc *dc);

/*
 * 首帧非黑像素比例（0~100）。返回负数表示还没抓到首帧。
 *
 * BitBlt 对"成功但全黑"的窗口无法从返回值区分，只能靠这个统计。
 * 硬件渲染 / DWM 合成的窗口（例如 Qt、Unity）常见全黑。
 */
float awc_dc_probe_percent(const struct awc_dc *dc);
