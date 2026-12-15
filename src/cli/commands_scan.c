#include "cli/commands_scan.h"
#include "core/scan.h"
#include "core/recommendations.h"
#include "core/history.h"
#include "output/text.h"
#include "output/json.h"
#include "platform/service_client.h"
#include "platform/service_ipc.h"
#include "cli/cli.h"
#include "cli/cli_exit.h"
#include "cli/cli_output.h"
#include "cli/exit_codes.h"

#include <stdio.h>
#include <stdlib.h>

int wt_cmd_scan(const WT_CliOptions *opts)
{
    if (opts != NULL && opts->via_service) {
        WT_Result pr = wt_service_client_ping(2000);
        if (pr != WT_OK) {
            if (pr == WT_ERR_ACCESS_DENIED) {
                wt_service_ipc_print_access_denied(stderr);
            }
            return wt_cli_exit_from_result(
                opts, pr, L"scan",
                wt_service_client_ipc_error_message(pr));
        }

        WT_CliOutput sink;
        FILE *out = wt_cli_output_begin(&sink, opts->output_path);
        int text_format;
        WT_Result r;
        if (out == NULL) {
            return wt_cli_exit_from_result(
                opts, WT_ERR_WIN32, L"scan",
                "Could not open output file.");
        }

        text_format = !wt_cli_is_json_mode(opts);
        r = wt_service_client_scan(
            0, opts->interval_ms > 0 ? opts->interval_ms : 0, text_format, out);
        if (r != WT_OK) {
            (void)wt_cli_output_end(&sink, 0);
            if (r == WT_ERR_ACCESS_DENIED) {
                wt_service_ipc_print_access_denied(stderr);
            }
            return wt_cli_exit_from_result(
                opts, r, L"scan", wt_service_client_ipc_error_message(r));
        }
        if (wt_cli_output_end(&sink, 1) != WT_OK) {
            return wt_cli_exit_from_result(
                opts, WT_ERR_WIN32, L"scan",
                "Could not write output file.");
        }
        return WT_EXIT_OK;
    }

    WT_ScanOptions scan_opts = {0};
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

    WT_ScanReport *report = (WT_ScanReport *)malloc(sizeof(WT_ScanReport));
    WT_RecommendationList *recs = NULL;
    WT_Result r;
    int want_recs;
    const WT_RecommendationList *recs_ptr;

    if (report == NULL) {
        return wt_cli_exit_from_result(opts, WT_ERR_OUT_OF_MEMORY, L"scan",
                                       "Out of memory.");
    }
    r = wt_run_scan(&scan_opts, report);
    if (r != WT_OK) {
        free(report);
        return wt_cli_exit_from_result(opts, r, L"scan", "Scan failed.");
    }

    want_recs = (opts == NULL || !opts->no_recommendations);
    if (want_recs) {
        recs = (WT_RecommendationList *)malloc(sizeof(*recs));
        if (recs == NULL) {
            free(report);
            return wt_cli_exit_from_result(opts, WT_ERR_OUT_OF_MEMORY, L"scan",
                                           "Out of memory.");
        }
        wt_generate_recommendations(report, recs);
    }
    recs_ptr = want_recs ? recs : NULL;

    /* Phase 98: persist scan JSON under %LOCALAPPDATA%\WinTune\history. */
    (void)wt_history_save_scan(report, recs_ptr, 0);

    if (opts != NULL && opts->json) {
        WT_CliOutput sink;
        FILE *out = wt_cli_output_begin(
            &sink, opts->output_path);
        if (out == NULL) {
            free(recs);
            free(report);
            return wt_cli_exit_from_result(
                opts, WT_ERR_WIN32, L"scan",
                "Could not open output file.");
        }

        wt_cli_configure_json_output(opts);
        wt_print_scan_report_json(report, recs_ptr, out);

        if (wt_cli_output_end(&sink, 1) != WT_OK) {
            free(recs);
            free(report);
            return wt_cli_exit_from_result(
                opts, WT_ERR_WIN32, L"scan",
                "Could not write output file.");
        }
        free(recs);
        free(report);
        return WT_EXIT_OK;
    }

    wt_print_scan_report_text(report, recs_ptr);
    free(recs);
    free(report);
    return WT_EXIT_OK;
}
