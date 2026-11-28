/*
 * awc-match.c —— 窗口匹配实现
 *
 * 许可证：GPL-2.0-or-later
 */

#include "awc-match.h"

#include <wchar.h>
#include <limits.h>

#define AWC_NO_MATCH INT_MIN

static wchar_t lower_ascii(wchar_t c)
{
	if (c >= L'A' && c <= L'Z')
		return (wchar_t)(c - L'A' + L'a');
	return c;
}

bool awc_wildcard_match(const wchar_t *pattern, const wchar_t *text)
{
	if (!pattern || !text)
		return false;

	/* 空模式 = 不限制 */
	if (pattern[0] == L'\0')
		return true;

	const wchar_t *p = pattern;
	const wchar_t *t = text;
	const wchar_t *star_p = NULL;
	const wchar_t *star_t = NULL;

	while (*t) {
		if (*p == L'*') {
			star_p = ++p;
			star_t = t;
		} else if (*p == L'?' || lower_ascii(*p) == lower_ascii(*t)) {
			++p;
			++t;
		} else if (star_p) {
			p = star_p;
			t = ++star_t;
		} else {
			return false;
		}
	}

	while (*p == L'*')
		++p;

	return *p == L'\0';
}

static bool has_wildcard(const wchar_t *s)
{
	for (; *s; ++s)
		if (*s == L'*' || *s == L'?')
			return true;
	return false;
}

/* 精确相等（大小写不敏感，无通配） */
static bool exact_equal(const wchar_t *a, const wchar_t *b)
{
	const wchar_t *x = a;
	const wchar_t *y = b;
	while (*x && *y) {
		if (lower_ascii(*x) != lower_ascii(*y))
			return false;
		++x;
		++y;
	}
	return *x == L'\0' && *y == L'\0';
}

/* 单个字段的评分贡献。返回 false 表示不匹配。 */
static bool field_score(const wchar_t *pattern, const wchar_t *text, int weight, int *score)
{
	if (pattern[0] == L'\0')
		return true; /* 不限制，不计分 */

	if (!awc_wildcard_match(pattern, text))
		return false;

	/* 精确命中给更高权重，通配命中不加分——这样多个候选时精确的胜出 */
	if (!has_wildcard(pattern) && exact_equal(pattern, text))
		*score -= weight;

	return true;
}

bool awc_score_window(const struct awc_window *w, const struct awc_match *m,
		      enum awc_priority prio, int *out_score)
{
	if (!w || !m || !out_score)
		return false;

	/* 三项全空则不匹配任何窗口，避免"随便采一个" */
	if (m->exe[0] == L'\0' && m->cls[0] == L'\0' && m->title[0] == L'\0')
		return false;

	const int w_prio = 4;
	const int w_other = 1;

	int title_w = (prio == AWC_PRIO_TITLE) ? w_prio : w_other;
	int class_w = (prio == AWC_PRIO_CLASS) ? w_prio : w_other;
	int exe_w = (prio == AWC_PRIO_EXE) ? w_prio : w_other;

	int score = 0;
	if (!field_score(m->title, w->title, title_w, &score))
		return false;
	if (!field_score(m->cls, w->cls, class_w, &score))
		return false;
	if (!field_score(m->exe, w->exe, exe_w, &score))
		return false;

	*out_score = score;
	return true;
}

/* ---------------------------------------------------------------- 同分择优 */

struct tie_pref {
	int foreground;
	int visible;
	int not_iconic;
	long long area;
};

static long long window_area(const struct awc_window *w)
{
	const long long wd = (long long)w->rect.right - (long long)w->rect.left;
	const long long ht = (long long)w->rect.bottom - (long long)w->rect.top;
	if (wd <= 0 || ht <= 0)
		return 0;
	return wd * ht;
}

/* 是否属于前台窗口：本身是前台，或前台窗口的 owner 链上就是它。
   后者对应 UIPlatform —— 前台是游戏主窗口，而 UIPlatform 挂在它的 owner 链上。 */
static bool is_foreground_family(const struct awc_window *w, HWND fg)
{
	if (!fg)
		return false;
	if (fg == w->hwnd)
		return true;

	HWND root = GetAncestor(fg, GA_ROOTOWNER);
	if (root && root == w->hwnd)
		return true;

	HWND walk = GetWindow(w->hwnd, GW_OWNER);
	for (int i = 0; walk && i < 8; ++i) {
		if (walk == fg)
			return true;
		walk = GetWindow(walk, GW_OWNER);
	}
	return false;
}

static void make_pref(const struct awc_window *w, HWND fg, struct tie_pref *p)
{
	p->foreground = is_foreground_family(w, fg) ? 1 : 0;
	p->visible = w->visible ? 1 : 0;
	p->not_iconic = w->iconic ? 0 : 1;
	p->area = window_area(w);
}

/* 返回 1 表示 a 优于 b，-1 表示劣于，0 表示完全相同；*rule 指出决定项 */
static int cmp_pref(const struct tie_pref *a, const struct tie_pref *b,
		    enum awc_tie_rule *rule)
{
	if (a->foreground != b->foreground) {
		*rule = AWC_TIE_FOREGROUND;
		return a->foreground > b->foreground ? 1 : -1;
	}
	if (a->visible != b->visible) {
		*rule = AWC_TIE_VISIBLE;
		return a->visible > b->visible ? 1 : -1;
	}
	if (a->not_iconic != b->not_iconic) {
		*rule = AWC_TIE_NOT_ICONIC;
		return a->not_iconic > b->not_iconic ? 1 : -1;
	}
	if (a->area != b->area) {
		*rule = AWC_TIE_AREA;
		return a->area > b->area ? 1 : -1;
	}
	*rule = AWC_TIE_NONE;
	return 0;
}

const char *awc_tie_rule_name(enum awc_tie_rule rule)
{
	switch (rule) {
	case AWC_TIE_FOREGROUND:
		return "前台窗口";
	case AWC_TIE_VISIBLE:
		return "可见性";
	case AWC_TIE_NOT_ICONIC:
		return "非最小化";
	case AWC_TIE_AREA:
		return "窗口面积";
	case AWC_TIE_NONE:
	default:
		return "无";
	}
}

struct awc_find_result awc_find(const struct awc_filter *f, const struct awc_match *m,
				enum awc_priority prio)
{
	struct awc_find_result res;
	RtlZeroMemory(&res, sizeof(res));

	struct awc_window wins[AWC_MAX_WINDOWS];
	const size_t n = awc_enumerate(f, wins, AWC_MAX_WINDOWS);

	/* 分数越小越优，初值必须是 INT_MAX 而不是"无匹配"哨兵值，
	   否则 score < best 永远为假，一个候选都记不下来。 */
	int best = INT_MAX;
	for (size_t i = 0; i < n; ++i) {
		int score;
		if (!awc_score_window(&wins[i], m, prio, &score))
			continue;

		res.candidates++;

		if (score < best) {
			best = score;
			res.best = wins[i];
			res.ties = 1;
		} else if (score == best) {
			res.ties++;
		}
	}

	if (res.ties == 0)
		return res;

	res.found = true;
	res.best_score = best;

	if (res.ties == 1)
		return res;

	/* 同分：收集所有并列者，按择优键排序，第一名唯一才允许采集 */
	struct {
		struct tie_pref pref;
		struct awc_window win;
	} top[32];
	int ntop = 0;

	const HWND fg = GetForegroundWindow();
	for (size_t i = 0; i < n && ntop < 32; ++i) {
		int score;
		if (!awc_score_window(&wins[i], m, prio, &score) || score != best)
			continue;
		make_pref(&wins[i], fg, &top[ntop].pref);
		top[ntop].win = wins[i];
		ntop++;
	}

	/* 插入排序，最多 32 项 */
	for (int i = 1; i < ntop; ++i) {
		int j = i;
		while (j > 0) {
			enum awc_tie_rule dummy;
			if (cmp_pref(&top[j].pref, &top[j - 1].pref, &dummy) <= 0)
				break;
			const struct tie_pref tp = top[j].pref;
			const struct awc_window tw = top[j].win;
			top[j].pref = top[j - 1].pref;
			top[j].win = top[j - 1].win;
			top[j - 1].pref = tp;
			top[j - 1].win = tw;
			--j;
		}
	}

	enum awc_tie_rule rule = AWC_TIE_NONE;
	const int decisive = cmp_pref(&top[0].pref, &top[1].pref, &rule);

	res.best = top[0].win;
	if (decisive == 0) {
		/* 择优键完全相同：确实无法区分，交回调用方拒绝 */
		res.ambiguous = true;
		res.tie_rule = AWC_TIE_NONE;
	} else {
		res.tie_broken = true;
		res.tie_rule = rule;
	}

	return res;
}
