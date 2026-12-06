#include "cli/commands_doctor.h"
#include "core/scan.h"
#include "core/recommendations.h"
#include "core/doctor_plan.h"
#include "system/updates.h"
#include "output/text.h"
#include "output/json.h"
#include "platform/service_client.h"
#include "platform/service_ipc.h"
#include "cli/cli.h"
#include "cli/cli_output.h"

#include <stdio.h>
#include <stdlib.h>

static void wt_print_doctor_summary(const WT_RecommendationList *recs)
{
    size_t high = 0, medium = 0, low = 0;
    size_t measured = 0, advisory = 0, applyable = 0;
    for (size_t i = 0; i < recs->count; ++i) {
        switch (recs->items[i].severity) {
        case WT_SEVERITY_CRITICAL:
        case WT_SEVERITY_HIGH:   high++;   break;
        case WT_SEVERITY_MEDIUM: medium++; break;
        default:                 low++;    break;
        }
        switch (wt_doctor_step_group(&recs->items[i])) {
        case WT_DOCTOR_GROUP_MEASURED:  measured++;  break;
        case WT_DOCTOR_GROUP_APPLYABLE: applyable++; break;
        default:                        advisory++;  break;
        }
    }

    printf("\nSummary: %zu recommendation(s)", recs->count);
    if (recs->count > 0) {
        printf(" - %zu measured, %zu advisory, %zu applyable", measured,
               advisory, applyable);
        printf(" (%zu high, %zu medium, %zu low/info)", high, medium, low);
    }
    printf("\n");
    if (high > 0) {
        printf("Start with the high-severity items above.\n");
    } else if (recs->count == 0) {
        printf("Nothing needs attention based on the current samples.\n");
    }
}

int wt_cmd_doctor(const WT_CliOptions *opts)
{
    if (opts != NULL && opts->via_service && !(opts->plan)) {
        WT_Result pr = wt_service_client_ping(2000);
        if (pr != WT_OK) {
            if (pr == WT_ERR_ACCESS_DENIED) {
                wt_service_ipc_print_access_denied(stderr);
            }
            fprintf(stderr, "wintune: %s\n",
                    wt_service_client_ipc_error_message(pr));
            return 1;
        }

        WT_CliOutput sink;
        FILE *out = wt_cli_output_begin(&sink, opts->output_path);
        int text_format;
        WT_Result r;
        if (out == NULL) {
            return 1;
        }

        text_format = !wt_cli_is_json_mode(opts);
        r = wt_service_client_scan(
            1, opts->interval_ms > 0 ? opts->interval_ms : 0, text_format, out);
        if (r != WT_OK) {
            (void)wt_cli_output_end(&sink, 0);
            if (r == WT_ERR_ACCESS_DENIED) {
                wt_service_ipc_print_access_denied(stderr);
            }
            fprintf(stderr, "wintune: %s\n",
                    wt_service_client_ipc_error_message(r));
            return 1;
        }
        if (wt_cli_output_end(&sink, 1) != WT_OK) {
            return 1;
        }
        return 0;
    }

    WT_ScanOptions scan_opts;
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
    WT_RecommendationList *recs;
    WT_DoctorPlan plan;
    WT_Result r;
    int plan_only;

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

    wt_doctor_plan_build(recs, &plan);

    plan_only = (opts != NULL && opts->plan);

    if (opts != NULL && opts->json) {
        WT_CliOutput sink;
        FILE *out = wt_cli_output_begin(&sink, opts->output_path);
        if (out == NULL) {
            free(recs);
            free(report);
            return 1;
        }
        if (plan_only) {
            wt_doctor_plan_print_json(out, &plan);
        } else {
            wt_print_scan_report_json(report, recs, out);
        }
        if (wt_cli_output_end(&sink, 1) != WT_OK) {
            free(recs);
            free(report);
            return 1;
        }
        free(recs);
        free(report);
        return 0;
    }

    if (!plan_only) {
        wt_print_scan_report_text(report, recs);
        wt_print_doctor_summary(recs);
    }
    wt_doctor_plan_print_text(stdout, &plan);
    free(recs);
    free(report);
    return 0;
}
