#include "cli/commands_report.h"
#include "cli/cli.h"
#include "cli/cli_output.h"
#include "core/scan.h"
#include "core/recommendations.h"
#include "core/history.h"
#include "output/text_report.h"
#include "output/json.h"

#include <stdio.h>
#include <stdlib.h>
#include <wchar.h>

static int wt_report_use_json(const WT_CliOptions *opts)
{
    if (opts == NULL) {
        return 0;
    }
    if (opts->format != NULL) {
        if (_wcsicmp(opts->format, L"json") == 0) {
            return 1;
        }
        if (_wcsicmp(opts->format, L"text") == 0) {
            return 0;
        }
        fwprintf(stderr,
                 L"wintune: unknown report format '%ls' (use text or json).\n",
                 opts->format);
        return -1;
    }
    return wt_cli_is_json_mode(opts);
}

int wt_cmd_report(const WT_CliOptions *opts)
{
    int json_mode = wt_report_use_json(opts);
    WT_CliOutput sink;
    FILE *out;

    if (json_mode < 0) {
        return 2;
    }

    WT_ScanOptions scan_opts;
    scan_opts.cpu_sample_ms =
        (opts != NULL && opts->interval_ms > 0) ? (unsigned int)opts->interval_ms : 0;
    scan_opts.sample_count =
        (opts != NULL && opts->samples > 0) ? (unsigned int)opts->samples : 0;
    scan_opts.sample_interval_ms =
        (opts != NULL && opts->interval_ms > 0) ? (unsigned int)opts->interval_ms : 0;
    scan_opts.top_limit = 15;

    WT_ScanReport *report = (WT_ScanReport *)malloc(sizeof(WT_ScanReport));
    WT_RecommendationList *recs;
    WT_Result r;

    if (report == NULL) {
        fprintf(stderr, "wintune: out of memory\n");
        return 1;
    }
    r = wt_run_scan(&scan_opts, report);
    if (r != WT_OK) {
        free(report);
        fprintf(stderr, "wintune: scan failed (%s)\n", wt_result_to_string(r));
        return 1;
    }

    recs = (WT_RecommendationList *)malloc(sizeof(*recs));
    if (recs == NULL) {
        free(report);
        fprintf(stderr, "wintune: out of memory\n");
        return 1;
    }
    wt_generate_recommendations(report, recs);
    (void)wt_history_save_scan(report, recs, 0);

    out = wt_cli_output_begin(&sink, opts != NULL ? opts->output_path : NULL);
    if (out == NULL) {
        free(recs);
        free(report);
        return 1;
    }

    if (json_mode) {
        wt_print_scan_report_json(report, recs, out);
    } else {
        wt_print_performance_report_text(out, report, recs);
    }

    if (wt_cli_output_end(&sink, 1) != WT_OK) {
        free(recs);
        free(report);
        return 1;
    }
    if (opts != NULL && opts->output_path != NULL &&
            !wt_cli_is_json_mode(opts)) {
        fwprintf(stderr, L"wintune: report written to '%ls'\n", opts->output_path);
    }

    free(recs);
    free(report);
    return 0;
}
