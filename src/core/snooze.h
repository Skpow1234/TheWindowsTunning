#ifndef WINTUNE_SNOOZE_H
#define WINTUNE_SNOOZE_H

#include <stddef.h>
#include <stdio.h>

#include "common/error.h"
#include "core/recommendations.h"

#define WT_SNOOZE_DEFAULT_DAYS 7u
#define WT_SNOOZE_MAX_DAYS 365u
#define WT_MAX_SNOOZE_ITEMS 64

/* Phase 92: local snooze of recommendation ids. No system mutation. */

WT_Result wt_paths_snooze_file(wchar_t *out, size_t count);

/* Add or refresh a snooze until now+days (1..WT_SNOOZE_MAX_DAYS). */
WT_Result wt_snooze_add(const char *rec_id, unsigned days);

/* Remove one id, or all when rec_id is NULL. */
WT_Result wt_snooze_clear(const char *rec_id);

/* 1 when id is currently snoozed (until_utc in the future). */
int wt_snooze_is_active(const char *rec_id);

/* Drop active snoozed findings from a recommendation list (in place). */
void wt_snooze_filter_recommendations(WT_RecommendationList *list);

/* Human or JSON list of active (+ optionally expired) entries. */
WT_Result wt_snooze_list(FILE *out, int json);

#endif /* WINTUNE_SNOOZE_H */
