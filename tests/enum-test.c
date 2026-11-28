/*
 * enum-test.c —— 枚举/匹配模块的独立验证程序（不依赖 OBS）
 *
 * 验证四件事：
 *   1. 原生 check_window_valid() 会拒绝 UIPlatform（复刻验证，确认问题存在）
 *   2. 本模块的过滤器能枚举到它（差异点生效）
 *   3. 三项匹配能唯一定位它，并给出一致的分数
 *   4. 歧义能被识别（人为构造：同进程内多个窗口命中同一条件）
 *
 * 许可证：GPL-2.0-or-later
 */

#include <stdio.h>
#include <stdlib.h>
#include <wchar.h>
#include <string.h>
#include <locale.h>
#include <fcntl.h>
#include <io.h>

#include "../src/awc-enum.h"
#include "../src/awc-match.h"

static const wchar_t *kind_name(enum awc_window_kind k)
{
	switch (k) {
	case AWC_KIND_TOPLEVEL:
		return L"TOPLEVEL";
	case AWC_KIND_OWNED:
		return L"OWNED";
	case AWC_KIND_CHILD:
		return L"CHILD";
	}
	return L"?";
}

static void print_window(const struct awc_window *w, const wchar_t *prefix)
{
	wprintf(L"%s HWND=0x%08llX PID=%lu [%s] %s\n", prefix, (unsigned long long)(uintptr_t)w->hwnd, w->pid,
		w->exe, w->cls);
	wprintf(L"%s   标题=\"%s\" Style=0x%08llX ExStyle=0x%08llX Vis=%d Iconic=%d Cloaked=%d %ldx%ld %s\n",
		prefix, w->title, (unsigned long long)(uintptr_t)w->style, (unsigned long long)(uintptr_t)w->exstyle, w->visible,
		w->iconic, w->cloaked, w->rect.right - w->rect.left, w->rect.bottom - w->rect.top,
		kind_name(w->kind));
}

int wmain(int argc, wchar_t **argv)
{
	_setmode(_fileno(stdout), _O_U8TEXT);
	SetConsoleOutputCP(CP_UTF8);

	struct awc_match m;
	RtlZeroMemory(&m, sizeof(m));
	wcscpy_s(m.exe, AWC_MAX_EXE, L"PlatformProcess.exe");
	wcscpy_s(m.cls, AWC_MAX_CLASS, L"Qt5158QWindowToolSaveBits");
	wcscpy_s(m.title, AWC_MAX_TITLE, L"UIPlatform");

	enum awc_priority prio = AWC_PRIO_TITLE;
	bool list_all = false;

	for (int i = 1; i < argc; ++i) {
		if (wcscmp(argv[i], L"--list") == 0)
			list_all = true;
		else if (wcsncmp(argv[i], L"--exe=", 6) == 0)
			wcscpy_s(m.exe, AWC_MAX_EXE, argv[i] + 6);
		else if (wcsncmp(argv[i], L"--class=", 8) == 0)
			wcscpy_s(m.cls, AWC_MAX_CLASS, argv[i] + 8);
		else if (wcsncmp(argv[i], L"--title=", 8) == 0)
			wcscpy_s(m.title, AWC_MAX_TITLE, argv[i] + 8);
		else if (wcsncmp(argv[i], L"--prio=", 7) == 0) {
			if (wcscmp(argv[i] + 7, L"exe") == 0)
				prio = AWC_PRIO_EXE;
			else if (wcscmp(argv[i] + 7, L"class") == 0)
				prio = AWC_PRIO_CLASS;
			else
				prio = AWC_PRIO_TITLE;
		}
	}

	wprintf(L"=== 1. 匹配条件 ===\n");
	wprintf(L"  进程名 : %s\n", m.exe[0] ? m.exe : L"(不限制)");
	wprintf(L"  类名   : %s\n", m.cls[0] ? m.cls : L"(不限制)");
	wprintf(L"  标题   : %s\n", m.title[0] ? m.title : L"(不限制)");
	wprintf(L"  优先级 : %s\n\n", prio == AWC_PRIO_EXE ? L"进程" : (prio == AWC_PRIO_CLASS ? L"类名" : L"标题"));

	/* ---------------- 2. 过滤条件对比 ---------------- */
	struct awc_filter off, on;
	awc_filter_defaults(&off);
	off.allow_tool_window = false; /* 模拟原生行为 */
	awc_filter_defaults(&on);      /* allow_tool_window = true */

	struct awc_window *buf = malloc(sizeof(struct awc_window) * AWC_MAX_WINDOWS);
	if (!buf) {
		wprintf(L"[错误] 内存分配失败\n");
		return 1;
	}

	const size_t n_off = awc_enumerate(&off, buf, AWC_MAX_WINDOWS);
	wprintf(L"=== 2. 枚举数量对比 ===\n");
	wprintf(L"  原生规则（拒绝 TOOLWINDOW）: %zu 个窗口\n", n_off);

	const size_t n_on = awc_enumerate(&on, buf, AWC_MAX_WINDOWS);
	wprintf(L"  本插件（放行 TOOLWINDOW）  : %zu 个窗口\n", n_on);
	wprintf(L"  差异                       : %zu 个\n\n", n_on - n_off);

	/* ---------------- 3. 原生 vs 本模块对目标窗口的判定 ---------------- */
	wprintf(L"=== 3. 目标窗口的原生判定 vs 本模块 ===\n");
	struct awc_find_result r = awc_find(&off, &m, prio);
	wprintf(L"  原生过滤下能否找到: %s\n", r.found ? L"能" : L"不能（符合预期）");

	r = awc_find(&on, &m, prio);
	wprintf(L"  本模块过滤下能否找到: %s\n", r.found ? L"能" : L"不能");
	if (r.found) {
		print_window(&r.best, L"  ");
		wprintf(L"  候选数=%d 并列数=%d 最佳分=%d 歧义=%s\n", r.candidates, r.ties,
			r.best_score, r.ambiguous ? L"是" : L"否");
		if (r.tie_broken) {
			wchar_t rb[64];
			MultiByteToWideChar(CP_UTF8, 0, awc_tie_rule_name(r.tie_rule), -1, rb, 64);
			wprintf(L"  同分择优: 依据「%ls」\n", rb);
		}
		wprintf(L"\n");
		wprintf(L"  逐项复刻原生 check_window_valid: %s\n",
			awc_native_check_window_valid(r.best.hwnd)
				? L"通过（与预期不符，请检查）"
				: L"拒绝（与预期一致，正是原生看不到它的原因）");
	} else {
		wprintf(L"  [失败] 未能枚举到目标窗口 —— 请确认游戏已启动且 UIPlatform 可见\n");
	}
	wprintf(L"\n");

	/* ---------------- 4. 同分择优 / 歧义识别 ---------------- */
	wprintf(L"=== 4. 同分择优（用宽泛条件人为制造多候选）===\n");
	struct awc_match loose;
	RtlZeroMemory(&loose, sizeof(loose));
	wcscpy_s(loose.exe, AWC_MAX_EXE, L"*");
	struct awc_find_result rl = awc_find(&on, &loose, AWC_PRIO_EXE);
	wprintf(L"  条件: 进程名=* （匹配所有窗口）\n");
	wprintf(L"  候选数=%d 并列数=%d 歧义=%s\n", rl.candidates, rl.ties,
		rl.ambiguous ? L"是" : L"否");
	if (rl.found) {
		if (rl.tie_broken) {
			wchar_t rb[64];
			MultiByteToWideChar(CP_UTF8, 0, awc_tie_rule_name(rl.tie_rule), -1, rb,
					    64);
			wprintf(L"  → 按「%ls」择优，选中: ", rb);
			print_window(&rl.best, L"");
		} else if (rl.ambiguous) {
			wprintf(L"  → 择优键完全相同，插件会拒绝采集（不随便取第一个）\n");
		}
	}

	/* ---------------- 5. 通配匹配自测 ---------------- */
	wprintf(L"\n=== 5. 通配匹配自测 ===\n");
	struct {
		const wchar_t *pat;
		const wchar_t *txt;
		bool expect;
	} cases[] = {
		{L"UIPlatform", L"UIPlatform", true},
		{L"uiplatform", L"UIPlatform", true},
		{L"UI*", L"UIPlatform", true},
		{L"*form", L"UIPlatform", true},
		{L"UI?latform", L"UIPlatform", true},
		{L"UIPlatform", L"UIPlatformX", false},
		{L"", L"任意", true},
	};
	int pass = 0, total = 0;
	for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i) {
		bool got = awc_wildcard_match(cases[i].pat, cases[i].txt);
		bool ok = (got == cases[i].expect);
		total++;
		if (ok)
			pass++;
		wprintf(L"  %-14s vs %-14s → %s  %s\n", cases[i].pat, cases[i].txt,
			got ? L"匹配" : L"不匹配", ok ? L"OK" : L"FAIL");
	}
	wprintf(L"  通过 %d/%d\n", pass, total);

	free(buf);
	return 0;
}
