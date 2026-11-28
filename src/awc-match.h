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

/* 同分时的择优依据，按此顺序依次比较，前一项相同才看下一项 */
enum awc_tie_rule {
	AWC_TIE_NONE = 0,
	AWC_TIE_FOREGROUND, /* 属于前台窗口（含其 owner 链） */
	AWC_TIE_VISIBLE,    /* 可见优先于不可见 */
	AWC_TIE_NOT_ICONIC, /* 非最小化优先 */
	AWC_TIE_AREA,       /* 面积大的优先 */
};

struct awc_find_result {
	bool found;
	bool ambiguous;      /* 同分且择优键完全相同 —— 无法判定，调用方必须拒绝 */
	int candidates;      /* 通过三项条件的窗口数 */
	int ties;            /* 并列于最佳分数的窗口数 */
	int best_score;

	/* 同分择优的痕迹（便于日志与排查） */
	bool tie_broken;            /* 发生过同分，已按规则选出唯一窗口 */
	enum awc_tie_rule tie_rule; /* 最终起决定作用的规则 */

	struct awc_window best;
};

/* 通配匹配：支持 *（任意长度）与 ?（单字符），大小写不敏感。 */
bool awc_wildcard_match(const wchar_t *pattern, const wchar_t *text);

/* 对单个窗口评分。返回 false 表示不匹配；越小越优。 */
bool awc_score_window(const struct awc_window *w, const struct awc_match *m,
		      enum awc_priority prio, int *out_score);

/*
 * 枚举 + 评分，找出最佳候选。
 *
 * 分数相同时不直接报歧义，而是按 AWC_TIE_FOREGROUND → VISIBLE → NOT_ICONIC → AREA
 * 依次择优，只有四项键完全一致才置 ambiguous = true。
 * 这样两个同名 UIPlatform 窗口（不同进程）时能稳定选到当前真正在用的那个，
 * 又不会在真正无法区分时随便抓一个。
 */
struct awc_find_result awc_find(const struct awc_filter *f, const struct awc_match *m,
				enum awc_priority prio);

/* 规则名的可读文本，用于日志 */
const char *awc_tie_rule_name(enum awc_tie_rule rule);
