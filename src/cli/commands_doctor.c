#include "cli/commands_doctor.h"
#include "core/scan.h"
#include "core/recommendations.h"
#include "core/doctor_plan.h"
#include "core/history.h"
#include "system/updates.h"
#include "output/text.h"
#include "output/json.h"
#include "actions/apply.h"
#include "actions/apply_preview.h"
#include "platform/service_client.h"
#include "platform/service_ipc.h"
#include "cli/cli.h"
#include "cli/cli_exit.h"
#include "cli/cli_output.h"
#include "cli/exit_codes.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>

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

/* Phase 117: optional scripting gate after a successful read-only doctor. */
static int wt_doctor_fail_on_exit(const WT_CliOptions *opts,
                                  const WT_RecommendationList *recs)
{
    WT_Severity min_sev;
    size_t i;
    if (opts == NULL || opts->fail_on == NULL || recs == NULL) {
        return WT_EXIT_OK;
    }
    if (_wcsicmp(opts->fail_on, L"critical") == 0) {
        min_sev = WT_SEVERITY_CRITICAL;
    } else if (_wcsicmp(opts->fail_on, L"high") == 0) {
        min_sev = WT_SEVERITY_HIGH;
    } else {
        return WT_EXIT_OK;
    }
    for (i = 0; i < recs->count; ++i) {
        if (recs->items[i].severity >= min_sev) {
            return WT_EXIT_THRESHOLD;
        }
    }
    return WT_EXIT_OK;
}

static int wt_utf8_to_wide(const char *utf8, wchar_t *out, size_t out_count)
{
    if (out == NULL || out_count == 0) {
        return 0;
    }
    out[0] = L'\0';
    if (utf8 == NULL || utf8[0] == '\0') {
        return 1;
    }
    return MultiByteToWideChar(CP_UTF8, 0, utf8, -1, out, (int)out_count) > 0;
}

/* Phase 87: apply only the first reversible guided-plan step. */
static int wt_doctor_apply_next(const WT_CliOptions *opts,
                                const WT_DoctorPlan *plan)
{
    const WT_DoctorPlanStep *step;
    char rec_utf8[64];
    char target_utf8[280];
    unsigned long delay = 0;
    wchar_t rec_id[64];
    wchar_t target_id[280];
    WT_Result r;
    char msg[512];

    step = wt_doctor_plan_next_reversible(plan);
    if (step == NULL) {
        if (plan->next_command[0] != '\0' && !plan->next_applyable) {
            fprintf(stderr,
                    "wintune: next step is review-only (not reversible apply):\n"
                    "  %s\n"
                    "Run that command, then re-check with 'wintune doctor --plan'.\n",
                    plan->next_command);
            return wt_cli_exit_from_result(opts, WT_ERR_NOT_SUPPORTED, L"doctor",
                                           "next step is review-only");
        }
        fprintf(stderr,
                "wintune: no reversible apply step in the current plan.\n"
                "Review with: wintune doctor --plan\n");
        return wt_cli_exit_from_result(opts, WT_ERR_NOT_FOUND, L"doctor",
                                       "no reversible apply step");
    }

    r = wt_doctor_parse_apply_action(step->command, rec_utf8, sizeof(rec_utf8),
                                     target_utf8, sizeof(target_utf8), &delay);
    if (r != WT_OK) {
        fprintf(stderr,
                "wintune: cannot parse next apply command:\n  %s\n",
                step->command);
        return wt_cli_exit_from_result(opts, r, L"doctor",
                                       "cannot parse next apply command");
    }
    if (!wt_utf8_to_wide(rec_utf8, rec_id, ARRAYSIZE(rec_id)) ||
        !wt_utf8_to_wide(target_utf8, target_id, ARRAYSIZE(target_id))) {
        fprintf(stderr, "wintune: failed to convert next apply ids\n");
        return wt_cli_exit_from_result(opts, WT_ERR_INVALID_ARGUMENT, L"doctor",
                                       "failed to convert next apply ids");
    }

    if (!wt_cli_is_json_mode(opts)) {
        printf("Doctor next: %s\n", step->command);
        if (step->title[0] != '\0') {
            printf("  %s\n", step->title);
        }
        printf("\n");
    }

    if (opts->dry_run) {
        WT_ApplyRequest req = {
            .rec_id = rec_id,
            .target_id = target_id[0] != L'\0' ? target_id : NULL,
            .delay_seconds = delay,
            .assume_yes = 0,
            .msg = NULL,
            .msg_cap = 0,
        };
        WT_ApplyPreview preview;
        r = wt_apply_preview_from_request(&req, &preview);
        if (wt_cli_is_json_mode(opts)) {
            wt_apply_preview_print_json(stdout, &preview);
        } else {
            wt_apply_preview_print_text(stdout, &preview);
        }
        return wt_cli_exit_from_result(opts, r, L"doctor",
                                       preview.summary[0] != '\0'
                                           ? preview.summary
                                           : NULL);
    }

    msg[0] = '\0';
    if (wt_cli_should_route_via_service(opts)) {
        WT_Result pr = wt_service_client_ping(2000);
        if (pr != WT_OK) {
            if (pr == WT_ERR_ACCESS_DENIED) {
                wt_service_ipc_print_access_denied(stderr);
            }
            return wt_cli_exit_from_result(
                opts, pr, L"doctor", wt_service_client_ipc_error_message(pr));
        }
        r = wt_service_client_apply(rec_id,
                                    target_id[0] != L'\0' ? target_id : NULL,
                                    delay, opts->yes, msg, sizeof(msg));
        if (r == WT_ERR_ACCESS_DENIED) {
            wt_service_ipc_print_access_denied(stderr);
        }
    } else {
        r = wt_apply_recommendation(rec_id,
                                    target_id[0] != L'\0' ? target_id : NULL,
                                    delay, opts->yes, msg, sizeof(msg));
    }

    if (wt_cli_is_json_mode(opts)) {
        printf("{\"command\":\"doctor --plan --next\",\"ok\":%s,"
               "\"rec_id\":\"%s\",\"message\":\"",
               (r == WT_OK) ? "true" : "false", rec_utf8);
        for (const char *p = msg; *p; ++p) {
            if (*p == '\\' || *p == '"') {
                fputc('\\', stdout);
            }
            fputc(*p, stdout);
        }
        fputs("\"}\n", stdout);
    } else if (msg[0] != '\0') {
        printf("%s\n", msg);
    }
    return wt_cli_exit_from_result(opts, r, L"doctor",
                                   msg[0] != '\0' ? msg : NULL);
}

int wt_cmd_doctor(const WT_CliOptions *opts)
{
    int want_next = (opts != NULL && opts->next);
    int plan_only;

    if (want_next && opts != NULL && !opts->plan) {
        fprintf(stderr,
                "wintune: --next requires --plan\n"
                "Usage: wintune doctor --plan --next [--yes] [--dry-run]\n");
        return wt_cli_exit_usage(opts, L"doctor", "--next requires --plan");
    }

    if (opts != NULL && opts->via_service && !(opts->plan) && !want_next) {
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
    (void)wt_history_save_scan(report, recs, 0);

    wt_doctor_plan_build(recs, &plan);

    plan_only = (opts != NULL && opts->plan);

    if (want_next) {
        int rc = wt_doctor_apply_next(opts, &plan);
        free(recs);
        free(report);
        return rc;
    }

    if (opts != NULL && opts->json) {
        WT_CliOutput sink;
        FILE *out = wt_cli_output_begin(&sink, opts->output_path);
        int rc;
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
        rc = wt_doctor_fail_on_exit(opts, recs);
        free(recs);
        free(report);
        return rc;
    }

    if (!plan_only) {
        wt_print_scan_report_text(report, recs);
        wt_print_doctor_summary(recs);
    }
    wt_doctor_plan_print_text(stdout, &plan);
    {
        int rc = wt_doctor_fail_on_exit(opts, recs);
        free(recs);
        free(report);
        return rc;
    }
}
