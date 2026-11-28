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
	int capture_calls; /* capture 调用次数，用于安排探测时机 */
	int probe_count;   /* 已探测次数 */
	bool probe_done;   /* 探测已定论 */
	float probe_pct;   /* 非黑像素比例（%），-1 表示尚未定论 */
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
	dc->probe_pct = -1.0f;

	BITMAPINFO bmi;
	RtlZeroMemory(&bmi, sizeof(bmi));
	bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
	bmi.bmiHeader.biWidth = (LONG)width;
	bmi.bmiHeader.biHeight = -(LONG)height; /* 负数 = 自上而下，与 gs_texture_set_image 一致 */
	bmi.bmiHeader.biPlanes = 1;
	bmi.bmiHeader.biBitCount = 32;
	bmi.bmiHeader.biCompression = BI_RGB;

	dc->mem_dc = CreateCompatibleDC(NULL);
	if (!dc->mem_dc) {
		blog(LOG_ERROR, "[awc] BitBlt: CreateCompatibleDC 失败 (err=%lu)",
		     (unsigned long)GetLastError());
		goto fail;
	}

	dc->dib = CreateDIBSection(dc->mem_dc, &bmi, DIB_RGB_COLORS, (void **)&dc->bits, NULL, 0);
	if (!dc->dib || !dc->bits) {
		blog(LOG_ERROR, "[awc] BitBlt: CreateDIBSection 失败 (err=%lu, %ux%u)",
		     (unsigned long)GetLastError(), width, height);
		goto fail;
	}

	dc->old_bmp = SelectObject(dc->mem_dc, dc->dib);

	/*
	 * 兼容性模式：使用普通动态纹理（原生 compatibility 分支的做法）。
	 *
	 * 注意这里必须传裸 NULL，不能传 &init_data：D3D11 后端只要 data != NULL
	 * 就会走 InitSRD，用 pSysMem = NULL 调 CreateTexture2D，返回 E_INVALIDARG，
	 * 表现为 gs_texture_create 返回 NULL。
	 */
	const uint32_t flags = GS_DYNAMIC;
	dc->tex = gs_texture_create(width, height, GS_BGRA, 1, NULL, flags);
	if (!dc->tex) {
		blog(LOG_ERROR, "[awc] BitBlt: gs_texture_create 失败 (%ux%u, flags=0x%X)",
		     width, height, flags);
		goto fail;
	}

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

	/*
	 * 首帧诊断：BitBlt 对某些硬件渲染的窗口会"成功但全黑"，
	 * 只看返回值无法判断，必须抽样看像素。抽样步长 8 像素，成本可忽略。
	 */
	dc->capture_calls++;
	if (!dc->probe_done &&
	    (dc->capture_calls == 1 || dc->capture_calls == 31 || dc->capture_calls == 91)) {
		const uint32_t stride = dc->width * 4;
		size_t total = 0, nonblack = 0;
		for (uint32_t y = 0; y < dc->height; y += 8) {
			const BYTE *row = dc->bits + (size_t)y * stride;
			for (uint32_t x = 0; x < dc->width; x += 8) {
				const BYTE *p = row + (size_t)x * 4;
				total++;
				if ((p[0] | p[1] | p[2]) != 0)
					nonblack++;
			}
		}

		const double pct = total ? (100.0 * (double)nonblack / (double)total) : 0.0;
		if ((float)pct > dc->probe_pct)
			dc->probe_pct = (float)pct;
		dc->probe_count++;

		/*
		 * 只在「采到内容」或「已经探了 3 次仍全黑」时定论。
		 * 窗口刚重建时首帧可能是黑屏，单次探测会误判成"不支持 BitBlt"。
		 */
		if (pct > 0.01 || dc->probe_count >= 3) {
			dc->probe_done = true;
			blog(LOG_INFO,
			     "[awc] BitBlt 画面诊断: %ux%u, 抽样 %llu 点, 非黑像素 %.2f%%（探测 %d 次）%s",
			     dc->width, dc->height, (unsigned long long)total,
			     (double)dc->probe_pct, dc->probe_count,
			     (dc->probe_pct <= 0.01f)
				     ? "（全黑，GDI 抓取在本机可能不可用，请改用 WGC）"
				     : "");
		}
	}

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

float awc_dc_probe_percent(const struct awc_dc *dc)
{
	return (dc && dc->probe_done) ? dc->probe_pct : -1.0f;
}
