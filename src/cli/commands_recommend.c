#include "cli/commands_recommend.h"
#include "core/scan.h"
#include "core/recommendations.h"
#include "system/updates.h"
#include "output/text.h"
#include "output/json.h"

#include <stdio.h>
#include <stdlib.h>

int wt_cmd_recommend(const WT_CliOptions *opts)
{
    WT_ScanOptions scan_opts;
    WT_ScanReport *report;
    WT_RecommendationList *recs;
    WT_Result r;

    scan_opts.cpu_sample_ms = (opts != NULL && opts->interval_ms > 0)
                                  ? (unsigned int)opts->interval_ms
                                  : 0;
    scan_opts.sample_count =
        (opts != NULL && opts->samples > 0) ? (unsigned int)opts->samples : 0;
    scan_opts.sample_interval_ms =
        (opts != NULL && opts->interval_ms > 0)
            ? (unsigned int)opts->interval_ms
            : 0;
    scan_opts.top_limit = 10;

    report = (WT_ScanReport *)malloc(sizeof(WT_ScanReport));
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

    if (report->updates_ok) {
        (void)wt_search_pending_updates(&report->updates);
    }

    recs = (WT_RecommendationList *)malloc(sizeof(*recs));
    if (recs == NULL) {
        free(report);
        fprintf(stderr, "wintune: out of memory\n");
        return 1;
    }
    wt_generate_recommendations(report, recs);

    if (opts != NULL && opts->json) {
        FILE *out = stdout;
        FILE *opened = NULL;
        if (opts->output_path != NULL) {
            if (_wfopen_s(&opened, opts->output_path, L"wb") != 0
                    || opened == NULL) {
                free(recs);
                free(report);
                fwprintf(stderr, L"wintune: could not open output file '%ls'\n",
                         opts->output_path);
                return 1;
            }
            out = opened;
        }

        wt_cli_configure_json_output(opts);
        wt_print_recommendations_json(recs, out);

        if (opened != NULL) {
            fclose(opened);
        }
        free(recs);
        free(report);
        return 0;
    }

    wt_print_recommendations_text(recs);
    free(recs);
    free(report);
    return 0;
}
