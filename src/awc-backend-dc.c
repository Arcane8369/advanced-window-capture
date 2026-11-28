/*
 * awc-backend-dc.c —— BitBlt 采集后端实现
 *
 * 思路与 OBS 的 dc-capture.c 相同（GDI 双缓冲 + 上传纹理），但为独立实现，
 * 未复制其代码。这样许可证上更干净，也不绑定其内部结构。
 *
 * 许可证：GPL-2.0-or-later
 */

#include "awc-backend-dc.h"

#include <obs-module.h>

struct awc_dc {
	HWND hwnd;
	HDC mem_dc;
	HBITMAP dib;
	BYTE *bits;
	HGDIOBJ old_bmp;
	gs_texture_t *tex;

	uint32_t width;
	uint32_t height;
	bool compatibility;
	bool valid;
};

struct awc_dc *awc_dc_open(HWND hwnd, uint32_t width, uint32_t height, bool compatibility)
{
	if (!hwnd || width == 0 || height == 0)
		return NULL;

	struct awc_dc *dc = bzalloc(sizeof(*dc));
	dc->hwnd = hwnd;
	dc->width = width;
	dc->height = height;
	dc->compatibility = compatibility;

	BITMAPINFO bmi;
	RtlZeroMemory(&bmi, sizeof(bmi));
	bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
	bmi.bmiHeader.biWidth = (LONG)width;
	bmi.bmiHeader.biHeight = -(LONG)height; /* 负数 = 自上而下，与 gs_texture_set_image 一致 */
	bmi.bmiHeader.biPlanes = 1;
	bmi.bmiHeader.biBitCount = 32;
	bmi.bmiHeader.biCompression = BI_RGB;

	dc->mem_dc = CreateCompatibleDC(NULL);
	if (!dc->mem_dc)
		goto fail;

	dc->dib = CreateDIBSection(dc->mem_dc, &bmi, DIB_RGB_COLORS, (void **)&dc->bits, NULL, 0);
	if (!dc->dib || !dc->bits)
		goto fail;

	dc->old_bmp = SelectObject(dc->mem_dc, dc->dib);

	/* 兼容性模式：使用普通动态纹理；否则用 GDI 纹理（原生 BitBlt 的默认做法） */
	const uint32_t flags = GS_DYNAMIC;
	const uint8_t *init_data = NULL;
	dc->tex = gs_texture_create(width, height, GS_BGRA, 1, &init_data, flags);
	if (!dc->tex)
		goto fail;

	dc->valid = true;
	return dc;

fail:
	blog(LOG_ERROR, "[awc] BitBlt 后端初始化失败 (%ux%u)", width, height);
	awc_dc_close(dc);
	return NULL;
}

void awc_dc_close(struct awc_dc *dc)
{
	if (!dc)
		return;

	if (dc->tex) {
		gs_texture_destroy(dc->tex);
		dc->tex = NULL;
	}
	if (dc->mem_dc) {
		if (dc->old_bmp)
			SelectObject(dc->mem_dc, dc->old_bmp);
		DeleteDC(dc->mem_dc);
		dc->mem_dc = NULL;
	}
	if (dc->dib) {
		DeleteObject(dc->dib);
		dc->dib = NULL;
	}
	bfree(dc);
}

bool awc_dc_capture(struct awc_dc *dc)
{
	if (!dc || !dc->valid || !dc->tex)
		return false;
	if (!IsWindow(dc->hwnd))
		return false;

	HDC src = GetDC(dc->hwnd);
	if (!src)
		return false;

	/* CAPTUREBLT：把分层窗口也一并抓进来 */
	const BOOL ok = BitBlt(dc->mem_dc, 0, 0, (int)dc->width, (int)dc->height, src, 0, 0,
			       SRCCOPY | CAPTUREBLT);
	ReleaseDC(dc->hwnd, src);

	if (!ok)
		return false;

	gs_texture_set_image(dc->tex, dc->bits, dc->width * 4, false);
	return true;
}

void awc_dc_render(struct awc_dc *dc)
{
	if (!dc || !dc->valid || !dc->tex)
		return;

	gs_effect_t *effect = obs_get_base_effect(OBS_EFFECT_DEFAULT);
	gs_eparam_t *image = gs_effect_get_param_by_name(effect, "image");
	gs_effect_set_texture(image, dc->tex);
	while (gs_effect_loop(effect, "Draw"))
		gs_draw_sprite(dc->tex, 0, dc->width, dc->height);
}

uint32_t awc_dc_width(const struct awc_dc *dc)
{
	return dc ? dc->width : 0;
}

uint32_t awc_dc_height(const struct awc_dc *dc)
{
	return dc ? dc->height : 0;
}
