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

	if (res.ties > 0) {
		res.found = true;
		res.best_score = best;
		res.ambiguous = res.ties > 1;
	}

	return res;
}
