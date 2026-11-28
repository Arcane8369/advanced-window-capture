/*
 * awc-match.h —— 窗口匹配
 *
 * 三项条件：进程名 / 窗口类名 / 窗口标题，均支持 * 与 ? 通配，大小写不敏感。
 * 空字符串表示"该项不限制"。
 *
 * 与 OBS 原生的差异：
 *   - 原生把三项编码进 "title:class:exe" 单字符串（# 与 : 需转义），易错且无法只按进程匹配
 *   - 本模块用三个独立字段
 *
 * 许可证：GPL-2.0-or-later
 */

#pragma once

#include "awc-enum.h"

enum awc_priority {
	AWC_PRIO_TITLE = 0,
	AWC_PRIO_CLASS = 1,
	AWC_PRIO_EXE = 2,
};

struct awc_match {
	wchar_t exe[AWC_MAX_EXE];
	wchar_t cls[AWC_MAX_CLASS];
	wchar_t title[AWC_MAX_TITLE];
};

struct awc_find_result {
	bool found;
	bool ambiguous;      /* 最佳分数被多个窗口并列 */
	int candidates;      /* 通过三项条件的窗口数 */
	int ties;            /* 并列于最佳分数的窗口数 */
	int best_score;
	struct awc_window best;
};

/* 通配匹配：支持 *（任意长度）与 ?（单字符），大小写不敏感。 */
bool awc_wildcard_match(const wchar_t *pattern, const wchar_t *text);

/* 对单个窗口评分。返回 false 表示不匹配；越小越优。 */
bool awc_score_window(const struct awc_window *w, const struct awc_match *m,
		      enum awc_priority prio, int *out_score);

/*
 * 枚举 + 评分，找出最佳候选。
 * 若最佳分被多个窗口并列，ambiguous = true 且 best 为其中第一项 ——
 * 调用方必须据此拒绝采集，而不是随便挑一个。
 */
struct awc_find_result awc_find(const struct awc_filter *f, const struct awc_match *m,
				enum awc_priority prio);
