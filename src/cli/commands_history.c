#include "cli/commands_history.h"

#include "cli/cli_exit.h"
#include "cli/exit_codes.h"
#include "common/error.h"
#include "core/history.h"
#include "core/recommendations.h"
#include "core/scan.h"

#include <stdio.h>
#include <stdlib.h>
#include <wchar.h>

int wt_cmd_history(const WT_CliOptions *opts)
{
    const wchar_t *sub = (opts != NULL) ? opts->arg1 : NULL;
    WT_Result r;

    if (sub == NULL || wcscmp(sub, L"list") == 0) {
        r = wt_history_list_print(stdout, opts != NULL && opts->json);
        return wt_cli_exit_from_result(opts, r, L"history", NULL);
    }

    if (wcscmp(sub, L"new") == 0) {
        WT_ScanOptions scan_opts = {0};
        WT_ScanReport *report;
        WT_RecommendationList *recs;
        scan_opts.sample_count =
            (opts != NULL && opts->samples > 0) ? (unsigned)opts->samples : 1;
        scan_opts.sample_interval_ms =
            (opts != NULL && opts->interval_ms > 0)
                ? (unsigned)opts->interval_ms
                : 200;
        report = (WT_ScanReport *)malloc(sizeof(*report));
        recs = (WT_RecommendationList *)malloc(sizeof(*recs));
        if (report == NULL || recs == NULL) {
            free(report);
            free(recs);
            return wt_cli_exit_from_result(opts, WT_ERR_OUT_OF_MEMORY, L"history",
                                           "Out of memory.");
        }
        r = wt_run_scan(&scan_opts, report);
        if (r != WT_OK) {
            free(report);
            free(recs);
            return wt_cli_exit_from_result(opts, r, L"history", "Scan failed.");
        }
        wt_generate_recommendations(report, recs);
        r = wt_history_print_new_findings(stdout, opts != NULL && opts->json,
                                          recs);
        free(recs);
        free(report);
        return wt_cli_exit_from_result(opts, r, L"history", NULL);
    }

    fwprintf(stderr,
             L"wintune: unknown history subcommand '%ls'. Use list or new.\n",
             sub);
    return wt_cli_exit_usage(opts, L"history", "unknown history subcommand");
}

int wt_cmd_baseline(const WT_CliOptions *opts)
{
    const wchar_t *sub = (opts != NULL) ? opts->arg1 : NULL;
    WT_Result r;

    if (sub == NULL) {
        fprintf(stderr,
                "Usage:\n"
                "  wintune baseline save\n"
                "  wintune baseline diff [--json]\n");
        return wt_cli_exit_usage(opts, L"baseline", "missing subcommand");
    }

    if (wcscmp(sub, L"save") == 0) {
        WT_ScanOptions scan_opts = {0};
        WT_ScanReport *report;
        WT_RecommendationList *recs;
        scan_opts.sample_count =
            (opts != NULL && opts->samples > 0) ? (unsigned)opts->samples : 1;
        scan_opts.sample_interval_ms =
            (opts != NULL && opts->interval_ms > 0)
                ? (unsigned)opts->interval_ms
                : 200;
        report = (WT_ScanReport *)malloc(sizeof(*report));
        recs = (WT_RecommendationList *)malloc(sizeof(*recs));
        if (report == NULL || recs == NULL) {
            free(report);
            free(recs);
            return wt_cli_exit_from_result(opts, WT_ERR_OUT_OF_MEMORY, L"baseline",
                                           "Out of memory.");
        }
        r = wt_run_scan(&scan_opts, report);
        if (r != WT_OK) {
            free(report);
            free(recs);
            return wt_cli_exit_from_result(opts, r, L"baseline", "Scan failed.");
        }
        wt_generate_recommendations(report, recs);
        (void)wt_history_save_scan(report, recs, 0);
        r = wt_baseline_save_scan(report, recs);
        free(recs);
        free(report);
        if (r == WT_OK && !(opts != NULL && opts->json)) {
            fputs("Baseline saved to %LOCALAPPDATA%\\WinTune\\baseline.json\n",
                  stdout);
        } else if (r == WT_OK && opts != NULL && opts->json) {
            fputs("{\"command\":\"baseline save\",\"ok\":true}\n", stdout);
        }
        return wt_cli_exit_from_result(opts, r, L"baseline", NULL);
    }

    if (wcscmp(sub, L"diff") == 0) {
        r = wt_baseline_diff_print(stdout, opts != NULL && opts->json);
        if (r == WT_ERR_NOT_FOUND) {
            return wt_cli_exit_from_result(
                opts, r, L"baseline",
                "Need a saved baseline and at least one history scan. "
                "Run: wintune baseline save");
        }
        return wt_cli_exit_from_result(opts, r, L"baseline", NULL);
    }

    fwprintf(stderr,
             L"wintune: unknown baseline subcommand '%ls'. Use save or diff.\n",
             sub);
    return wt_cli_exit_usage(opts, L"baseline", "unknown baseline subcommand");
}

int wt_cmd_diff(const WT_CliOptions *opts)
{
    WT_Result r;
    if (opts == NULL || opts->arg1 == NULL || opts->arg2 == NULL) {
        fprintf(stderr,
                "Usage: wintune diff <report-a.json> <report-b.json> [--json]\n");
        return wt_cli_exit_usage(opts, L"diff", "diff requires two file paths");
    }
    r = wt_report_diff_files(opts->arg1, opts->arg2, stdout,
                             opts->json);
    if (r == WT_ERR_NOT_FOUND) {
        return wt_cli_exit_from_result(opts, r, L"diff",
                                       "Could not read one or both report files.");
    }
    return wt_cli_exit_from_result(opts, r, L"diff", NULL);
}

int wt_cmd_retention(const WT_CliOptions *opts)
{
    unsigned hist_days = 0;
    unsigned roll_days = 0;
    WT_Result r;
    if (opts != NULL && opts->days > 0) {
        hist_days = (unsigned)opts->days;
        roll_days = (unsigned)opts->days;
    }
    r = wt_retention_run(hist_days, roll_days, stdout,
                         opts != NULL && opts->json);
    return wt_cli_exit_from_result(opts, r, L"retention", NULL);
}
