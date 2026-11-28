/*
 * awc-source.c —— Advanced Window Capture 视频源
 *
 * 与原生 window_capture 的差异仅在于窗口枚举/过滤/匹配与 AUTO 策略；
 * 采集、渲染、生命周期尽量对齐原生实现。
 *
 * 许可证：GPL-2.0-or-later
 */

#include <obs-module.h>
#include <util/platform.h>

#include "awc-enum.h"
#include "awc-match.h"
#include "awc-backend-wgc.h"
#include "awc-backend-dc.h"
#include "awc-audio.h"

/* ---------------------------------------------------------------- 设置键 */

#define S_WINDOW "window"
#define S_MATCH_EXE "match_exe"
#define S_MATCH_CLASS "match_class"
#define S_MATCH_TITLE "match_title"
#define S_METHOD "method"
#define S_PRIORITY "priority"
#define S_CURSOR "cursor"
#define S_CLIENT_AREA "client_area"
#define S_FORCE_SDR "force_sdr"
#define S_COMPAT "compatibility"
#define S_ALLOW_TOOL "allow_tool_window"
#define S_AUDIO "capture_audio"
#define S_STATUS "status"

#define TEXT_NAME obs_module_text("AdvancedWindowCapture")
#define TEXT_WINDOW obs_module_text("Awc.Window")
#define TEXT_SELECT obs_module_text("Awc.Window.Select")
#define TEXT_MATCH_EXE obs_module_text("Awc.Match.Exe")
#define TEXT_MATCH_CLASS obs_module_text("Awc.Match.Class")
#define TEXT_MATCH_TITLE obs_module_text("Awc.Match.Title")
#define TEXT_METHOD obs_module_text("Awc.Method")
#define TEXT_PRIORITY obs_module_text("Awc.Priority")
#define TEXT_CURSOR obs_module_text("Awc.Cursor")
#define TEXT_CLIENT_AREA obs_module_text("Awc.ClientArea")
#define TEXT_FORCE_SDR obs_module_text("Awc.ForceSdr")
#define TEXT_COMPAT obs_module_text("Awc.Compatibility")
#define TEXT_ALLOW_TOOL obs_module_text("Awc.AllowToolWindow")
#define TEXT_AUDIO obs_module_text("Awc.CaptureAudio")
#define TEXT_STATUS obs_module_text("Awc.Diag")
#define TEXT_REFRESH obs_module_text("Awc.Refresh")

enum awc_method { AWC_METHOD_AUTO = 0, AWC_METHOD_WGC = 1, AWC_METHOD_BITBLT = 2 };
enum awc_backend { AWC_BACKEND_NONE = 0, AWC_BACKEND_WGC = 1, AWC_BACKEND_DC = 2 };

#define AWC_RELOCATE_INTERVAL 1.0f
#define AWC_MAX_FAILS 5

struct awc_source {
	obs_source_t *source;

	/* 配置快照 */
	struct awc_filter filter;
	struct awc_match match;
	enum awc_priority prio;
	int method;
	bool cursor;
	bool client_area;
	bool force_sdr;
	bool compatibility;
	bool audio;

	/* 运行时 */
	HWND hwnd;
	struct awc_wgc *wgc;
	struct awc_dc *dc;
	struct awc_audio *audio_engine;
	unsigned long audio_pid;
	int backend;
	float retry_timer;
	int fail_count;
	bool ambiguous;
	bool minimized;
	bool dc_probe_reported;
	wchar_t status[256];
	uint32_t last_w;
	uint32_t last_h;
};

/* ---------------------------------------------------------------- 状态文本 */

static void set_status(struct awc_source *s, const wchar_t *fmt, ...)
{
	va_list args;
	va_start(args, fmt);
	_vsnwprintf_s(s->status, _countof(s->status), _TRUNCATE, fmt, args);
	va_end(args);
}

static void status_append(struct awc_source *s, const wchar_t *text)
{
	wcscat_s(s->status, _countof(s->status), L" | ");
	wcscat_s(s->status, _countof(s->status), text);
}

/* ---------------------------------------------------------------- 采集生命周期 */

static void release_capture(struct awc_source *s)
{
	/* 纹理与 WGC 会话都必须在 graphics 上下文中释放 */
	obs_enter_graphics();
	if (s->wgc) {
		awc_wgc_close(s->wgc);
		s->wgc = NULL;
	}
	if (s->dc) {
		awc_dc_close(s->dc);
		s->dc = NULL;
	}
	obs_leave_graphics();

	s->backend = AWC_BACKEND_NONE;
	s->dc_probe_reported = false;
	s->last_w = 0;
	s->last_h = 0;
}

/* ---------------------------------------------------------------- 音频 */

static void stop_audio(struct awc_source *s)
{
	if (s->audio_engine) {
		awc_audio_stop(s->audio_engine);
		s->audio_engine = NULL;
	}
	s->audio_pid = 0;
}

/*
 * 音频跟随窗口所属进程：窗口换了（重建 / 换进程）就重建会话，窗口没了就停。
 *
 * 原生窗口采集把音频委托给私有源 wasapi_process_output_capture，但那个源内部
 * 仍用 ms_find_window() 定位窗口，同样过 check_window_valid()，对
 * WS_EX_TOOLWINDOW 窗口必然失败。因此这里改为按 PID 直接做进程回环。
 * 语义仍与原生一致：采的是「目标窗口所属进程（含子进程）」的声音。
 */
static void sync_audio(struct awc_source *s)
{
	if (!s->audio) {
		if (s->audio_engine)
			blog(LOG_INFO, "[awc] 已关闭音频采集");
		stop_audio(s);
		obs_source_set_audio_active(s->source, false);
		return;
	}

	DWORD pid = 0;
	if (!s->hwnd || !IsWindow(s->hwnd) || !GetWindowThreadProcessId(s->hwnd, &pid) || !pid) {
		stop_audio(s);
		return;
	}

	if (s->audio_engine && s->audio_pid == pid)
		return;

	if (s->audio_engine) {
		blog(LOG_INFO, "[awc] 窗口进程变化（%lu -> %lu），重建音频会话",
		     (unsigned long)s->audio_pid, (unsigned long)pid);
		stop_audio(s);
	}

	s->audio_engine = awc_audio_start(s->source, pid);
	if (s->audio_engine) {
		s->audio_pid = pid;
		obs_source_set_audio_active(s->source, true);
		blog(LOG_INFO, "[awc] 音频跟随窗口进程: pid=%lu", (unsigned long)pid);
	} else {
		blog(LOG_WARNING, "[awc] 音频会话创建失败（pid=%lu）", (unsigned long)pid);
	}
}

static bool start_wgc(struct awc_source *s)
{
	if (!awc_wgc_available()) {
		status_append(s, L"WGC 不可用（libobs-winrt 缺失）");
		return false;
	}

	s->wgc = awc_wgc_open(s->hwnd, s->cursor, s->client_area, s->force_sdr);
	if (!s->wgc) {
		status_append(s, L"WGC 初始化失败（详见 OBS 日志）");
		return false;
	}

	s->backend = AWC_BACKEND_WGC;
	s->last_w = awc_wgc_width(s->wgc);
	s->last_h = awc_wgc_height(s->wgc);
	status_append(s, L"采集方式: WGC");
	blog(LOG_INFO, "[awc] 采集已建立: WGC, HWND=0x%08IX, %ux%u",
	     (unsigned long long)(uintptr_t)s->hwnd, s->last_w, s->last_h);
	return true;
}

static bool start_dc(struct awc_source *s)
{
	RECT rc;
	if (!GetClientRect(s->hwnd, &rc))
		return false;

	const uint32_t w = (uint32_t)(rc.right - rc.left);
	const uint32_t h = (uint32_t)(rc.bottom - rc.top);
	if (w == 0 || h == 0) {
		status_append(s, L"客户区尺寸为 0");
		return false;
	}

	s->dc = awc_dc_open(s->hwnd, w, h, s->compatibility);
	if (!s->dc) {
		status_append(s, L"BitBlt 初始化失败");
		return false;
	}

	s->backend = AWC_BACKEND_DC;
	s->last_w = w;
	s->last_h = h;
	status_append(s, L"采集方式: BitBlt");
	blog(LOG_INFO, "[awc] 采集已建立: BitBlt, HWND=0x%08IX, %ux%u",
	     (unsigned long long)(uintptr_t)s->hwnd, w, h);
	return true;
}

/* 依据 method 尝试建立采集。AUTO = 先 WGC，失败再 BitBlt。 */
static void start_capture(struct awc_source *s)
{
	obs_enter_graphics();

	bool ok = false;
	switch (s->method) {
	case AWC_METHOD_WGC:
		ok = start_wgc(s);
		if (!ok)
			status_append(s, L"（仅 WGC 模式，不会切换后端）");
		break;
	case AWC_METHOD_BITBLT:
		ok = start_dc(s);
		break;
	case AWC_METHOD_AUTO:
	default:
		ok = start_wgc(s);
		if (!ok)
			ok = start_dc(s);
		break;
	}

	obs_leave_graphics();

	if (!ok) {
		blog(LOG_WARNING, "[awc] 采集初始化失败（method=%d, 第 %d 次）", s->method,
		     s->fail_count + 1);
		s->fail_count++;
		if (s->fail_count >= AWC_MAX_FAILS)
			status_append(s, L"连续失败已达上限，暂停重试");
	} else {
		s->fail_count = 0;
	}
}

/* ---------------------------------------------------------------- 窗口定位 */

static void do_relocate(struct awc_source *s)
{
	struct awc_find_result r = awc_find(&s->filter, &s->match, s->prio);

	if (!r.found) {
		s->hwnd = NULL;
		s->ambiguous = false;
		set_status(s, L"未找到匹配窗口（候选 %d）", r.candidates);
		char exe_u[256] = {0}, cls_u[512] = {0}, title_u[1024] = {0};
		os_wcs_to_utf8(s->match.exe, 0, exe_u, sizeof(exe_u));
		os_wcs_to_utf8(s->match.cls, 0, cls_u, sizeof(cls_u));
		os_wcs_to_utf8(s->match.title, 0, title_u, sizeof(title_u));
		blog(LOG_WARNING,
		     "[awc] 未找到匹配窗口: exe=\"%s\" class=\"%s\" title=\"%s\" tool_window=%d 候选=%d",
		     exe_u, cls_u, title_u, s->filter.allow_tool_window ? 1 : 0, r.candidates);
		return;
	}

	if (r.ambiguous) {
		blog(LOG_WARNING, "[awc] 匹配歧义: %d 个窗口同分 %d", r.ties, r.best_score);
		/* 需求：歧义必须明确处理，不能随便取第一个 */
		s->hwnd = NULL;
		s->ambiguous = true;
		set_status(s, L"匹配到 %d 个同等窗口，无法确定目标；请细化进程名/类名/标题", r.ties);
		return;
	}

	if (r.tie_broken) {
		char exe_u[AWC_MAX_EXE * 3] = {0};
		os_wcs_to_utf8(r.best.exe, 0, exe_u, sizeof(exe_u));
		blog(LOG_INFO,
		     "[awc] 同分择优: %d 个窗口同分 %d，按「%s」选中 HWND=0x%08IX exe=%s",
		     r.ties, r.best_score, awc_tie_rule_name(r.tie_rule),
		     (unsigned long long)(uintptr_t)r.best.hwnd, exe_u);
	}

	s->hwnd = r.best.hwnd;
	s->ambiguous = false;
	{
		char exe_u[256] = {0}, title_u[1024] = {0};
		os_wcs_to_utf8(r.best.exe, 0, exe_u, sizeof(exe_u));
		os_wcs_to_utf8(r.best.title, 0, title_u, sizeof(title_u));
		blog(LOG_INFO, "[awc] 定位到窗口 HWND=0x%08IX exe=%s title=%s",
		     (unsigned long long)(uintptr_t)r.best.hwnd, exe_u, title_u);
	}
	set_status(s, L"已定位 HWND=0x%08IX [%s] %s", (unsigned long long)(uintptr_t)r.best.hwnd,
		   r.best.exe, r.best.title);
	if (r.tie_broken) {
		wchar_t rule[64] = {0};
		os_utf8_to_wcs(awc_tie_rule_name(r.tie_rule), 0, rule, 64);
		status_append(s, rule);
		status_append(s, L"择优");
	}
}

/* ---------------------------------------------------------------- 回调 */

static const char *awc_getname(void *unused)
{
	UNUSED_PARAMETER(unused);
	return TEXT_NAME;
}

static void *awc_create(obs_data_t *settings, obs_source_t *source)
{
	struct awc_source *s = bzalloc(sizeof(*s));
	s->source = source;

	awc_filter_defaults(&s->filter);
	set_status(s, L"初始化");

	obs_source_update(source, settings);
	return s;
}

static void awc_destroy(void *data)
{
	struct awc_source *s = data;
	if (!s)
		return;

	stop_audio(s);
	release_capture(s);
	bfree(s);
}

static void awc_update(void *data, obs_data_t *settings)
{
	struct awc_source *s = data;

	const char *exe = obs_data_get_string(settings, S_MATCH_EXE);
	const char *cls = obs_data_get_string(settings, S_MATCH_CLASS);
	const char *title = obs_data_get_string(settings, S_MATCH_TITLE);

	os_utf8_to_wcs(exe ? exe : "", 0, s->match.exe, AWC_MAX_EXE);
	os_utf8_to_wcs(cls ? cls : "", 0, s->match.cls, AWC_MAX_CLASS);
	os_utf8_to_wcs(title ? title : "", 0, s->match.title, AWC_MAX_TITLE);

	s->prio = (enum awc_priority)obs_data_get_int(settings, S_PRIORITY);
	s->method = (int)obs_data_get_int(settings, S_METHOD);
	s->cursor = obs_data_get_bool(settings, S_CURSOR);
	s->client_area = obs_data_get_bool(settings, S_CLIENT_AREA);
	s->force_sdr = obs_data_get_bool(settings, S_FORCE_SDR);
	s->compatibility = obs_data_get_bool(settings, S_COMPAT);
	s->filter.allow_tool_window = obs_data_get_bool(settings, S_ALLOW_TOOL);

	const bool audio = obs_data_get_bool(settings, S_AUDIO);
	if (s->audio != audio) {
		s->audio = audio;
		blog(LOG_INFO, "[awc] 音频采集: %s", audio ? "开" : "关");
		if (!audio)
			stop_audio(s);
	}

	/* 配置变化 → 丢弃现有采集，重新定位 */
	release_capture(s);
	s->hwnd = NULL;
	s->fail_count = 0;
	s->retry_timer = 0;

	if (s->match.exe[0] || s->match.cls[0] || s->match.title[0])
		do_relocate(s);
	else
		set_status(s, L"未选择窗口");

	blog(LOG_INFO, "[awc] 设置更新: exe=%s class=%s title=%s method=%d tool_window=%d",
	     exe ? exe : "", cls ? cls : "", title ? title : "", s->method,
	     s->filter.allow_tool_window ? 1 : 0);
}

static void awc_get_defaults(obs_data_t *defaults)
{
	obs_data_set_default_int(defaults, S_METHOD, AWC_METHOD_AUTO);
	obs_data_set_default_int(defaults, S_PRIORITY, AWC_PRIO_TITLE);
	obs_data_set_default_bool(defaults, S_CURSOR, true);
	obs_data_set_default_bool(defaults, S_CLIENT_AREA, true);
	obs_data_set_default_bool(defaults, S_FORCE_SDR, false);
	obs_data_set_default_bool(defaults, S_COMPAT, false);
	obs_data_set_default_bool(defaults, S_ALLOW_TOOL, true);
	obs_data_set_default_bool(defaults, S_AUDIO, false);
	obs_data_set_default_string(defaults, S_MATCH_EXE, "");
	obs_data_set_default_string(defaults, S_MATCH_CLASS, "");
	obs_data_set_default_string(defaults, S_MATCH_TITLE, "");
}

static void awc_hide(void *data)
{
	struct awc_source *s = data;
	if (!s)
		return;
	stop_audio(s);
	release_capture(s);
}

static void awc_tick(void *data, float seconds)
{
	struct awc_source *s = data;
	if (!s)
		return;

	if (!obs_source_showing(s->source))
		return;

	/* 音频独立于视频后端，每 tick 按当前窗口同步一次 */
	sync_audio(s);

	/* 无匹配条件：不做任何事 */
	if (!s->match.exe[0] && !s->match.cls[0] && !s->match.title[0])
		return;

	/* 失败过多则进入长间隔重试，避免空转刷日志 */
	if (s->fail_count >= AWC_MAX_FAILS) {
		s->retry_timer += seconds;
		if (s->retry_timer < 10.0f)
			return;
		s->retry_timer = 0;
		s->fail_count = 0;
	}

	/* 窗口失效 → 定期重新定位 */
	if (!s->hwnd || !IsWindow(s->hwnd)) {
		if (s->backend != AWC_BACKEND_NONE)
			release_capture(s);

		s->hwnd = NULL;
		s->retry_timer += seconds;
		if (s->retry_timer < AWC_RELOCATE_INTERVAL)
			return;
		s->retry_timer = 0;

		do_relocate(s);
		if (!s->hwnd)
			return;
	}

	/* 最小化：WGC 无法采集，释放并等待恢复 */
	if (IsIconic(s->hwnd)) {
		if (!s->minimized) {
			s->minimized = true;
			release_capture(s);
			set_status(s, L"窗口已最小化，暂停采集");
		}
		return;
	}
	if (s->minimized) {
		s->minimized = false;
		s->retry_timer = AWC_RELOCATE_INTERVAL; /* 下一 tick 立即重建 */
	}

	/* 建立采集 */
	if (s->backend == AWC_BACKEND_NONE) {
		start_capture(s);
		if (s->backend == AWC_BACKEND_NONE)
			return;
	}

	/* 校验会话有效性 / 尺寸变化 */
	if (s->backend == AWC_BACKEND_WGC) {
		/* 不能用"没收到新帧"判断失败：WGC 是变化驱动的 */
		if (!awc_wgc_active(s->wgc)) {
			release_capture(s);
			return;
		}

		const uint32_t w = awc_wgc_width(s->wgc);
		const uint32_t h = awc_wgc_height(s->wgc);
		if (w != s->last_w || h != s->last_h) {
			s->last_w = w;
			s->last_h = h;
			blog(LOG_INFO, "[awc] 采集尺寸更新: %ux%u", w, h);
		}
	} else if (s->backend == AWC_BACKEND_DC) {
		obs_enter_graphics();
		awc_dc_capture(s->dc);
		const float pct = awc_dc_probe_percent(s->dc);
		obs_leave_graphics();

		/* 首帧统计出来后立即反馈，避免"有画面框但全黑"无从判断 */
		if (!s->dc_probe_reported && pct >= 0.0f) {
			s->dc_probe_reported = true;
			if (pct <= 0.01f) {
				status_append(s, L"BitBlt 画面全黑（GDI 抓取可能不可用，建议改用 WGC）");
			} else {
				wchar_t buf[64] = {0};
				_snwprintf_s(buf, _countof(buf), _TRUNCATE,
					     L"非黑像素 %.1f%%", (double)pct);
				status_append(s, buf);
			}
		}
	}
}

static void awc_render(void *data, gs_effect_t *effect)
{
	struct awc_source *s = data;
	UNUSED_PARAMETER(effect);
	if (!s)
		return;

	if (s->backend == AWC_BACKEND_WGC && s->wgc)
		awc_wgc_render(s->wgc);
	else if (s->backend == AWC_BACKEND_DC && s->dc)
		awc_dc_render(s->dc);
}

static uint32_t awc_width(void *data)
{
	struct awc_source *s = data;
	if (!s || !s->hwnd)
		return 0;
	if (s->backend == AWC_BACKEND_WGC)
		return awc_wgc_width(s->wgc);
	if (s->backend == AWC_BACKEND_DC)
		return awc_dc_width(s->dc);
	return 0;
}

static uint32_t awc_height(void *data)
{
	struct awc_source *s = data;
	if (!s || !s->hwnd)
		return 0;
	if (s->backend == AWC_BACKEND_WGC)
		return awc_wgc_height(s->wgc);
	if (s->backend == AWC_BACKEND_DC)
		return awc_dc_height(s->dc);
	return 0;
}

static enum gs_color_space awc_color_space(void *data, size_t count,
					   const enum gs_color_space *preferred_spaces)
{
	struct awc_source *s = data;
	enum gs_color_space capture_space = GS_CS_SRGB;

	if (s && s->backend == AWC_BACKEND_WGC && s->wgc)
		capture_space = (enum gs_color_space)awc_wgc_color_space(s->wgc);

	for (size_t i = 0; i < count; ++i) {
		if (preferred_spaces[i] == capture_space)
			return capture_space;
	}
	return capture_space;
}

/* ---------------------------------------------------------------- 属性面板 */

static bool on_window_changed(obs_properties_t *props, obs_property_t *p, obs_data_t *settings)
{
	UNUSED_PARAMETER(props);
	UNUSED_PARAMETER(p);

	const char *val = obs_data_get_string(settings, S_WINDOW);
	if (!val || !*val)
		return true;

	/* 编码格式：exe \t class \t title */
	char buf[512];
	snprintf(buf, sizeof(buf), "%s", val);

	char *parts[3] = {buf, NULL, NULL};
	char *p1 = strchr(buf, '\t');
	if (p1) {
		*p1 = '\0';
		parts[1] = p1 + 1;
		char *p2 = strchr(parts[1], '\t');
		if (p2) {
			*p2 = '\0';
			parts[2] = p2 + 1;
		}
	}

	obs_data_set_string(settings, S_MATCH_EXE, parts[0] ? parts[0] : "");
	obs_data_set_string(settings, S_MATCH_CLASS, parts[1] ? parts[1] : "");
	obs_data_set_string(settings, S_MATCH_TITLE, parts[2] ? parts[2] : "");

	return true; /* 刷新属性，让三个文本框同步显示 */
}

static bool on_refresh(obs_properties_t *props, obs_property_t *p, void *data)
{
	UNUSED_PARAMETER(props);
	UNUSED_PARAMETER(p);

	struct awc_source *s = data;
	if (s && s->source)
		obs_source_update_properties(s->source);
	return false;
}

static obs_properties_t *awc_properties(void *data)
{
	struct awc_source *s = data;
	obs_properties_t *ppts = obs_properties_create();

	/* ---- 窗口列表 ---- */
	obs_property_t *p = obs_properties_add_list(ppts, S_WINDOW, TEXT_WINDOW,
						    OBS_COMBO_TYPE_LIST, OBS_COMBO_FORMAT_STRING);
	obs_property_list_add_string(p, TEXT_SELECT, "");

	struct awc_window *wins = bzalloc(sizeof(struct awc_window) * AWC_MAX_WINDOWS);
	if (wins) {
		struct awc_filter f;
		awc_filter_defaults(&f);
		if (s)
			f = s->filter;

		const size_t n = awc_enumerate(&f, wins, AWC_MAX_WINDOWS);
		for (size_t i = 0; i < n; ++i) {
			char exe[AWC_MAX_EXE * 3] = {0};
			char cls[AWC_MAX_CLASS * 3] = {0};
			char title[AWC_MAX_TITLE * 3] = {0};
			os_wcs_to_utf8(wins[i].exe, 0, exe, sizeof(exe));
			os_wcs_to_utf8(wins[i].cls, 0, cls, sizeof(cls));
			os_wcs_to_utf8(wins[i].title, 0, title, sizeof(title));

			char label[640];
			snprintf(label, sizeof(label), "[%s] %s  (%s)", exe,
				 title[0] ? title : "—", cls);

			char value[768];
			snprintf(value, sizeof(value), "%s\t%s\t%s", exe, cls, title);

			obs_property_list_add_string(p, label, value);
		}
		bfree(wins);
	}
	obs_property_set_modified_callback(p, on_window_changed);

	/* ---- 匹配条件（可手工填写）---- */
	obs_properties_add_text(ppts, S_MATCH_EXE, TEXT_MATCH_EXE, OBS_TEXT_DEFAULT);
	obs_properties_add_text(ppts, S_MATCH_CLASS, TEXT_MATCH_CLASS, OBS_TEXT_DEFAULT);
	obs_properties_add_text(ppts, S_MATCH_TITLE, TEXT_MATCH_TITLE, OBS_TEXT_DEFAULT);

	/* ---- 过滤 ---- */
	obs_properties_add_bool(ppts, S_ALLOW_TOOL, TEXT_ALLOW_TOOL);

	/* ---- 采集 ---- */
	p = obs_properties_add_list(ppts, S_METHOD, TEXT_METHOD, OBS_COMBO_TYPE_LIST,
				    OBS_COMBO_FORMAT_INT);
	obs_property_list_add_int(p, obs_module_text("Awc.Method.Auto"), AWC_METHOD_AUTO);
	obs_property_list_add_int(p, obs_module_text("Awc.Method.Wgc"), AWC_METHOD_WGC);
	obs_property_list_add_int(p, obs_module_text("Awc.Method.BitBlt"), AWC_METHOD_BITBLT);

	p = obs_properties_add_list(ppts, S_PRIORITY, TEXT_PRIORITY, OBS_COMBO_TYPE_LIST,
				    OBS_COMBO_FORMAT_INT);
	obs_property_list_add_int(p, obs_module_text("Awc.Priority.Title"), AWC_PRIO_TITLE);
	obs_property_list_add_int(p, obs_module_text("Awc.Priority.Class"), AWC_PRIO_CLASS);
	obs_property_list_add_int(p, obs_module_text("Awc.Priority.Exe"), AWC_PRIO_EXE);

	obs_properties_add_bool(ppts, S_CURSOR, TEXT_CURSOR);
	obs_properties_add_bool(ppts, S_CLIENT_AREA, TEXT_CLIENT_AREA);
	obs_properties_add_bool(ppts, S_FORCE_SDR, TEXT_FORCE_SDR);
	obs_properties_add_bool(ppts, S_COMPAT, TEXT_COMPAT);

	/* ---- 音频（位置与原生一致：放在采集相关选项之后）---- */
	p = obs_properties_add_bool(ppts, S_AUDIO, TEXT_AUDIO);
	obs_property_set_long_description(p, obs_module_text("Awc.CaptureAudio.Desc"));

	/* ---- 诊断 ---- */
	char status_utf8[1024] = {0};
	if (s)
		os_wcs_to_utf8(s->status, 0, status_utf8, sizeof(status_utf8));
	p = obs_properties_add_text(ppts, S_STATUS, TEXT_STATUS, OBS_TEXT_INFO);
	obs_property_set_long_description(p, status_utf8);

	obs_properties_add_button(ppts, "refresh", TEXT_REFRESH, on_refresh);

	return ppts;
}

/* ---------------------------------------------------------------- 源定义 */

struct obs_source_info awc_source_info = {
	.id = "awc_window_capture",
	.type = OBS_SOURCE_TYPE_INPUT,
	.output_flags = OBS_SOURCE_VIDEO | OBS_SOURCE_AUDIO | OBS_SOURCE_CUSTOM_DRAW |
			OBS_SOURCE_SRGB,
	.get_name = awc_getname,
	.create = awc_create,
	.destroy = awc_destroy,
	.update = awc_update,
	.get_defaults = awc_get_defaults,
	.get_properties = awc_properties,
	.video_tick = awc_tick,
	.video_render = awc_render,
	.hide = awc_hide,
	.get_width = awc_width,
	.get_height = awc_height,
	.video_get_color_space = awc_color_space,
	.icon_type = OBS_ICON_TYPE_WINDOW_CAPTURE,
};
