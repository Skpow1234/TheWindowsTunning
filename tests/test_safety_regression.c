#include "actions/action_map.h"
#include "actions/safe_actions.h"
#include "common/error.h"
#include "service/service_policy.h"

#include <stdio.h>
#include <string.h>
#include <wchar.h>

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

/* Phase 94 + 95 + 97 regression suite for safe apply completion. */
int main(void)
{
    char msg[256];
    WT_ApplyRequest req;
    size_t i;

    /* ---- Phase 94: locked advisory families stay advisory ---- */
    expect_true(wt_apply_is_advisory_rec_id(L"WT-MEMORY-001") != 0, "memory");
    expect_true(wt_apply_is_advisory_rec_id(L"WT-MEMORY-999") != 0,
                "memory prefix");
    expect_true(wt_apply_is_advisory_rec_id(L"WT-DISK-006") != 0, "disk-006");
    expect_true(wt_apply_is_advisory_rec_id(L"WT-CPU-001") != 0, "cpu");
    expect_true(wt_apply_is_advisory_rec_id(L"WT-BOOT-001") != 0, "boot");
    expect_true(wt_apply_is_advisory_rec_id(L"WT-UPDATE-001") != 0, "update");
    expect_true(wt_apply_is_advisory_rec_id(L"WT-UNINSTALL-001") != 0,
                "uninstall");
    expect_true(wt_apply_spec_lookup(L"WT-MEMORY-001") == NULL,
                "memory not in apply map");
    expect_true(wt_apply_spec_lookup(L"WT-DISK-001") == NULL,
                "disk not in apply map");

    for (i = 0; i < wt_apply_spec_count(); ++i) {
        const WT_ApplySpec *s = wt_apply_spec_at(i);
        expect_true(s != NULL, "spec at");
        expect_true(!wt_apply_is_advisory_rec_id(s->rec_id),
                    "apply map id must not be advisory");
    }

    memset(&req, 0, sizeof(req));
    req.rec_id = L"WT-DISK-006";
    req.msg = msg;
    req.msg_cap = sizeof(msg);
    req.assume_yes = 1;
    expect_int(wt_apply_from_request(&req), WT_ERR_NOT_SUPPORTED,
               "disk-006 apply refused even with --yes");

    req.rec_id = L"WT-MEMORY-001";
    expect_int(wt_apply_from_request(&req), WT_ERR_NOT_SUPPORTED,
               "memory apply refused with --yes");

    /* ---- Phase 95: --yes cannot disable/restart Defender / WU / firewall ---- */
    expect_int(wt_action_restart_service(L"WinDefend", 1, msg, sizeof(msg)),
               WT_ERR_NOT_SUPPORTED, "WinDefend + --yes");
    expect_int(wt_action_restart_service(L"wuauserv", 1, msg, sizeof(msg)),
               WT_ERR_NOT_SUPPORTED, "wuauserv + --yes");
    expect_int(wt_action_restart_service(L"MpsSvc", 1, msg, sizeof(msg)),
               WT_ERR_NOT_SUPPORTED, "MpsSvc firewall + --yes");
    expect_int(wt_action_restart_service(L"BFE", 1, msg, sizeof(msg)),
               WT_ERR_NOT_SUPPORTED, "BFE + --yes");
    expect_int(wt_action_restart_service(L"WdNisSvc", 1, msg, sizeof(msg)),
               WT_ERR_NOT_SUPPORTED, "WdNisSvc + --yes");

    expect_true(wt_apply_spec_lookup(L"WT-DEFENDER-DISABLE") == NULL,
                "no defender-disable apply id");
    expect_true(wt_apply_spec_lookup(L"WT-FIREWALL-DISABLE") == NULL,
                "no firewall-disable apply id");
    expect_true(wt_apply_spec_lookup(L"WT-UPDATE-DISABLE") == NULL,
                "no wu-disable apply id");

    /* ---- Phase 96: confirm source records --yes vs interactive ---- */
    wt_action_begin_confirm_source(1);
    expect_true(strcmp(wt_action_confirm_source(), "--yes") == 0, "source --yes");
    wt_action_begin_confirm_source(0);
    expect_true(strcmp(wt_action_confirm_source(), "interactive") == 0,
                "source interactive");
    wt_action_lock_confirm_source();
    wt_action_begin_confirm_source(1);
    expect_true(strcmp(wt_action_confirm_source(), "interactive") == 0,
                "lock preserves interactive");
    wt_action_unlock_confirm_source();
    wt_action_begin_confirm_source(1);
    expect_true(strcmp(wt_action_confirm_source(), "--yes") == 0,
                "unlock allows --yes");

    /* ---- Phase 97: missing target id fails (no guessing) ---- */
    req.rec_id = L"WT-STARTUP-DISABLE";
    req.target_id = NULL;
    req.assume_yes = 1;
    expect_int(wt_apply_from_request(&req), WT_ERR_INVALID_ARGUMENT,
               "startup-disable needs target");
    req.rec_id = L"WT-STARTUP-001";
    expect_int(wt_apply_from_request(&req), WT_ERR_INVALID_ARGUMENT,
               "startup-001 needs target");
    req.rec_id = L"WT-STARTUP-002";
    expect_int(wt_apply_from_request(&req), WT_ERR_INVALID_ARGUMENT,
               "startup-002 needs target");
    req.rec_id = L"WT-STARTUP-DELAY";
    expect_int(wt_apply_from_request(&req), WT_ERR_INVALID_ARGUMENT,
               "startup-delay needs target");
    req.rec_id = L"WT-TASK-DISABLE";
    expect_int(wt_apply_from_request(&req), WT_ERR_INVALID_ARGUMENT,
               "task-disable needs target");
    req.rec_id = L"WT-TASK-DELAY";
    expect_int(wt_apply_from_request(&req), WT_ERR_INVALID_ARGUMENT,
               "task-delay needs target");
    req.target_id = L"";
    req.rec_id = L"WT-STARTUP-DISABLE";
    expect_int(wt_apply_from_request(&req), WT_ERR_INVALID_ARGUMENT,
               "empty target refused");

    /* ---- Phase 127: service policy cannot enable an advisory id ---- */
    {
        static const wchar_t *profiles[] = {
            L"balanced", L"performance", L"light", L"on-demand", NULL};
        WT_ServicePolicy policy;
        size_t pi;
        for (pi = 0; profiles[pi] != NULL; ++pi) {
            expect_true(wt_service_policy_from_name(profiles[pi], &policy) ==
                            WT_OK,
                        "policy profile loads");
            expect_true(wt_apply_is_advisory_rec_id(L"WT-MEMORY-001") != 0,
                        "advisory stays advisory under every profile");
            expect_true(wt_apply_spec_lookup(L"WT-MEMORY-001") == NULL,
                        "advisory has no apply spec under every profile");
            expect_true(wt_apply_is_advisory_rec_id(L"WT-UPDATE-001") != 0,
                        "update advisory stays advisory");
            expect_true(wt_apply_spec_lookup(L"WT-UPDATE-001") == NULL,
                        "update advisory has no apply spec");
            (void)policy; /* scan knobs only; no apply widen field exists */
        }
    }

    if (g_failed) {
        fputs("safety regression tests failed\n", stderr);
        return 1;
    }
    fputs("safety regression tests passed\n", stdout);
    return 0;
}
