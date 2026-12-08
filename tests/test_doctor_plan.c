#include "core/doctor_plan.h"
#include "core/recommendations.h"

#include <stdio.h>
#include <string.h>
#include <windows.h>

static int g_failed = 0;

static void expect_true(int cond, const char *label)
{
    if (!cond) {
        fprintf(stderr, "FAIL %s\n", label);
        g_failed = 1;
    }
}

static void expect_int(int got, int want, const char *label)
{
    if (got != want) {
        fprintf(stderr, "FAIL %s: got %d want %d\n", label, got, want);
        g_failed = 1;
    }
}

static void fill_rec(WT_Recommendation *r, const char *id, const char *title,
                     const char *action, WT_Severity sev, int apply_style)
{
    memset(r, 0, sizeof(*r));
    strncpy_s(r->id, sizeof(r->id), id, _TRUNCATE);
    strncpy_s(r->title, sizeof(r->title), title, _TRUNCATE);
    strncpy_s(r->action, sizeof(r->action), action, _TRUNCATE);
    r->severity = sev;
    r->risk = WT_RISK_LOW;
    r->confidence_percent = 80;
    strncpy_s(r->confidence_basis, sizeof(r->confidence_basis),
              "unit-test basis", _TRUNCATE);
    r->rollback_available = apply_style;
    (void)apply_style;
}

int main(void)
{
    WT_RecommendationList recs;
    memset(&recs, 0, sizeof(recs));

    fill_rec(&recs.items[0], "WT-STARTUP-002", "Delay heavy startup",
             "wintune apply WT-STARTUP-002 \"HKCU\\Run:App\" --seconds 30",
             WT_SEVERITY_MEDIUM, 1);
    fill_rec(&recs.items[1], "WT-POWER-001", "Use High performance",
             "wintune apply WT-POWER-001", WT_SEVERITY_LOW, 1);
    fill_rec(&recs.items[2], "WT-MEMORY-001", "Memory pressure",
             "Close heavy apps or review startup", WT_SEVERITY_HIGH, 0);
    fill_rec(&recs.items[3], "WT-BLOCKER-001", "Apps blocking reboot",
             "wintune blockers", WT_SEVERITY_MEDIUM, 0);
    fill_rec(&recs.items[4], "WT-TASK-001", "Delay logon task",
             "wintune apply WT-TASK-DELAY \"task:\\Vendor\\App\" --seconds 30",
             WT_SEVERITY_LOW, 1);
    recs.count = 5;

    expect_true(wt_doctor_step_is_applyable(&recs.items[0]) == 1, "startup apply");
    expect_true(wt_doctor_step_is_applyable(&recs.items[1]) == 1, "power apply");
    expect_true(wt_doctor_step_is_applyable(&recs.items[2]) == 0, "memory review");
    expect_true(wt_doctor_step_is_applyable(&recs.items[3]) == 0, "blocker review");
    expect_true(wt_doctor_step_is_applyable(&recs.items[4]) == 1, "task apply");

    expect_true(wt_doctor_step_group(&recs.items[0]) == WT_DOCTOR_GROUP_APPLYABLE,
                "startup group applyable");
    expect_true(wt_doctor_step_group(&recs.items[2]) == WT_DOCTOR_GROUP_MEASURED,
                "memory group measured");
    expect_true(wt_doctor_step_group(&recs.items[3]) == WT_DOCTOR_GROUP_ADVISORY,
                "blocker group advisory");

    WT_DoctorPlan plan;
    expect_true(wt_doctor_plan_build(&recs, &plan) == WT_OK, "build ok");
    expect_int((int)plan.count, 5, "count");
    expect_int((int)plan.measured_count, 1, "measured");
    expect_int((int)plan.advisory_count, 1, "advisory");
    expect_int((int)plan.applyable_count, 3, "applyable");
    expect_int((int)plan.review_count, 2, "review");

    /* Phase 76 order: measured -> advisory -> applyable */
    expect_true(strcmp(plan.steps[0].rec_id, "WT-MEMORY-001") == 0, "1st memory");
    expect_true(plan.steps[0].group == WT_DOCTOR_GROUP_MEASURED, "1st measured");
    expect_true(strcmp(plan.steps[1].rec_id, "WT-BLOCKER-001") == 0, "2nd blocker");
    expect_true(plan.steps[1].group == WT_DOCTOR_GROUP_ADVISORY, "2nd advisory");
    expect_true(strcmp(plan.steps[2].rec_id, "WT-POWER-001") == 0, "3rd power");
    expect_true(strcmp(plan.steps[3].rec_id, "WT-STARTUP-002") == 0, "4th startup");
    expect_true(strcmp(plan.steps[4].rec_id, "WT-TASK-001") == 0, "5th task");
    expect_true(plan.steps[2].group == WT_DOCTOR_GROUP_APPLYABLE, "3rd applyable");

    expect_true(plan.steps[2].depends_on[0] != '\0' &&
                    strcmp(plan.steps[2].depends_on, "WT-BLOCKER-001") == 0,
                "power after blocker");
    expect_true(plan.steps[3].depends_on[0] != '\0' &&
                    strcmp(plan.steps[3].depends_on, "WT-POWER-001") == 0,
                "startup after power");
    expect_true(plan.steps[4].depends_on[0] != '\0' &&
                    strcmp(plan.steps[4].depends_on, "WT-STARTUP-002") == 0,
                "task after startup");

    expect_true(strcmp(plan.steps[0].confidence_basis, "unit-test basis") == 0,
                "doctor step copies confidence basis");

    /* Phase 77: next command prefers first applyable (power). */
    expect_true(strcmp(plan.next_rec_id, "WT-POWER-001") == 0, "next rec id");
    expect_true(strcmp(plan.next_command, "wintune apply WT-POWER-001") == 0,
                "next command");
    expect_true(plan.next_applyable == 1, "next applyable");

    {
        char path[MAX_PATH];
        char buf[4096];
        FILE *f;
        size_t n;
        DWORD tmp_len = GetTempPathA((DWORD)sizeof(path), path);
        expect_true(tmp_len > 0 && tmp_len < sizeof(path), "temp path");
        if (tmp_len > 0 && tmp_len < sizeof(path)) {
            strncat_s(path, sizeof(path), "wintune-doctor-plan-test.txt",
                      _TRUNCATE);
            if (fopen_s(&f, path, "wb") != 0) {
                f = NULL;
            }
            expect_true(f != NULL, "open doctor plan text");
            if (f != NULL) {
                wt_doctor_plan_print_text(f, &plan);
                fclose(f);
                if (fopen_s(&f, path, "rb") != 0) {
                    f = NULL;
                }
                expect_true(f != NULL, "reopen doctor plan text");
                if (f != NULL) {
                    n = fread(buf, 1, sizeof(buf) - 1, f);
                    buf[n] = '\0';
                    fclose(f);
                    expect_true(strstr(buf, "Confidence basis: unit-test basis") !=
                                    NULL,
                                "doctor plan text prints confidence basis");
                    expect_true(strstr(buf, "Measured findings") != NULL,
                                "doctor plan text has measured section");
                    expect_true(strstr(buf, "Advisory") != NULL,
                                "doctor plan text has advisory section");
                    expect_true(strstr(buf, "Applyable with confirmation") != NULL,
                                "doctor plan text has applyable section");
                    expect_true(strstr(buf, "1 measured, 1 advisory, 3 applyable") !=
                                    NULL,
                                "doctor plan text prints group counts");
                    expect_true(strstr(buf, "Next command") != NULL,
                                "doctor plan text has next command section");
                    expect_true(strstr(buf, "wintune apply WT-POWER-001") != NULL,
                                "doctor plan text prints next command");
                }
            }
            DeleteFileA(path);
        }
    }

    /* Measured/advisory only: next falls back to first plan step. */
    {
        WT_RecommendationList review_only;
        WT_DoctorPlan review_plan;
        memset(&review_only, 0, sizeof(review_only));
        fill_rec(&review_only.items[0], "WT-MEMORY-001", "Memory pressure",
                 "wintune memory", WT_SEVERITY_HIGH, 0);
        fill_rec(&review_only.items[1], "WT-BLOCKER-001", "Blockers",
                 "wintune blockers", WT_SEVERITY_MEDIUM, 0);
        review_only.count = 2;
        expect_true(wt_doctor_plan_build(&review_only, &review_plan) == WT_OK,
                    "review-only build");
        expect_true(strcmp(review_plan.next_rec_id, "WT-MEMORY-001") == 0,
                    "review-only next is measured first");
        expect_true(strcmp(review_plan.next_command, "wintune memory") == 0,
                    "review-only next command");
        expect_true(review_plan.next_applyable == 0, "review-only not applyable");
        expect_true(wt_doctor_plan_next_reversible(&review_plan) == NULL,
                    "review-only has no reversible apply");
    }

    /* Phase 87: first reversible applyable step + action parser. */
    {
        const WT_DoctorPlanStep *rev = wt_doctor_plan_next_reversible(&plan);
        char rec_id[64];
        char target[280];
        unsigned long delay = 0;

        expect_true(rev != NULL, "has reversible step");
        expect_true(rev != NULL && strcmp(rev->rec_id, "WT-POWER-001") == 0,
                    "first reversible is power");
        expect_true(wt_doctor_parse_apply_action(
                        "wintune apply WT-POWER-001", rec_id, sizeof(rec_id),
                        target, sizeof(target), &delay) == WT_OK,
                    "parse power apply");
        expect_true(strcmp(rec_id, "WT-POWER-001") == 0, "parse power id");
        expect_true(target[0] == '\0', "parse power no target");
        expect_true(delay == 0, "parse power no delay");

        expect_true(wt_doctor_parse_apply_action(
                        "wintune apply WT-STARTUP-002 \"HKCU\\Run:App\" "
                        "--seconds 30",
                        rec_id, sizeof(rec_id), target, sizeof(target),
                        &delay) == WT_OK,
                    "parse startup delay apply");
        expect_true(strcmp(rec_id, "WT-STARTUP-002") == 0, "parse startup id");
        expect_true(strcmp(target, "HKCU\\Run:App") == 0, "parse startup target");
        expect_true(delay == 30, "parse startup seconds");

        expect_true(wt_doctor_parse_apply_action("wintune memory", rec_id,
                                                 sizeof(rec_id), target,
                                                 sizeof(target),
                                                 &delay) == WT_ERR_NOT_SUPPORTED,
                    "reject non-apply action");
    }

    expect_true(wt_doctor_plan_build(NULL, &plan) == WT_ERR_INVALID_ARGUMENT,
                "null recs");

    if (g_failed) {
        fputs("doctor plan tests failed\n", stderr);
        return 1;
    }
    fputs("doctor plan tests passed\n", stdout);
    return 0;
}
