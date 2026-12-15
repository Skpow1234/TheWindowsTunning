#ifndef WINTUNE_HISTORY_H
#define WINTUNE_HISTORY_H

#include <stddef.h>
#include <stdio.h>
#include <wchar.h>
#include <windows.h>

#include "common/error.h"
#include "core/report_model.h"
#include "core/recommendations.h"
#include "system/boot.h"

#define WT_HISTORY_KEEP_DEFAULT 30u
#define WT_HISTORY_KEEP_MAX 200u
#define WT_HISTORY_MAX_LIST 64

/* Phase 98–105: local scan history under %LOCALAPPDATA%\WinTune\history. */

WT_Result wt_paths_baseline_file(wchar_t *out, size_t count);
WT_Result wt_paths_settings_file(wchar_t *out, size_t count);

/* Save a scan JSON into history and prune to keep_count (0 = default). */
WT_Result wt_history_save_scan(const WT_ScanReport *report,
                               const WT_RecommendationList *recs,
                               unsigned keep_count);

/* Newest history file path. WT_ERR_NOT_FOUND when empty. */
WT_Result wt_history_latest_path(wchar_t *out, size_t count);

/* Second-newest (previous) history file. */
WT_Result wt_history_previous_path(wchar_t *out, size_t count);

typedef struct WT_HistoryListItem {
    wchar_t name[64];
    wchar_t path[MAX_PATH];
    char stamp[32];
} WT_HistoryListItem;

WT_Result wt_history_list(WT_HistoryListItem *items, size_t cap, size_t *out_count);
WT_Result wt_history_list_print(FILE *out, int json);

/* Phase 99 */
WT_Result wt_baseline_save_from_latest(void);
WT_Result wt_baseline_save_scan(const WT_ScanReport *report,
                                const WT_RecommendationList *recs);
WT_Result wt_baseline_diff_print(FILE *out, int json);

/* Phase 100: diff two JSON report files (metrics + recommendation ids). */
WT_Result wt_report_diff_files(const wchar_t *path_a, const wchar_t *path_b,
                               FILE *out, int json);

/* Phase 101: recommendation ids in `current` not present in previous history. */
WT_Result wt_history_print_new_findings(FILE *out, int json,
                                        const WT_RecommendationList *current);

/* Phase 102: ASCII chart of boot history durations. */
void wt_boot_history_print_chart(FILE *out, const WT_BootHistory *hist);

/* Phase 103: expire history older than days; rollback older than days.
 * days==0 uses defaults (history 30d, rollback 90d). */
WT_Result wt_retention_run(unsigned history_days, unsigned rollback_days,
                           FILE *out, int json);

/* Phase 104: one-line CPU/mem/disk trend vs previous history sample. */
void wt_history_print_trend_line(FILE *out, const WT_ScanReport *report);

/* Phase 110 / 119: local defaults in %LOCALAPPDATA%\WinTune\settings.json. */
typedef struct WT_CliDefaults {
    int has_theme;
    wchar_t theme[64];
    int has_samples;
    long samples;
    int has_interval_ms;
    long interval_ms;
} WT_CliDefaults;

WT_Result wt_settings_load_defaults(WT_CliDefaults *out);
WT_Result wt_settings_save_theme(const wchar_t *theme_name);
WT_Result wt_settings_load_theme(wchar_t *out, size_t count);

#endif /* WINTUNE_HISTORY_H */
