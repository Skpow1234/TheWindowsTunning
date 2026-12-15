#include "actions/apply_preview.h"
#include "actions/action_map.h"
#include "system/power.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include <windows.h>
#include <strsafe.h>

static int g_failed = 0;

static void expect_int(int got, int want, const char *label)
{
    if (got != want) {
        fprintf(stderr, "FAIL %s: got %d want %d\n", label, got, want);
        g_failed = 1;
    }
}

static void expect_true(int cond, const char *label)
{
    if (!cond) {
        fprintf(stderr, "FAIL %s\n", label);
        g_failed = 1;
    }
}

int main(void)
{
    WT_ApplyPreview preview;
    WT_ApplyRequest req;

    /* Power preview is read-only and should never mutate. */
    expect_int(wt_apply_preview_power(WT_POWER_HIGH_PERF, &preview), WT_OK,
               "preview power high");
    expect_true(preview.action_type[0] != L'\0', "power action_type set");
    expect_true(preview.previous_value[0] != L'\0' || preview.would_mutate == 0
                    || preview.summary[0] != '\0',
                "power previous or summary");
    expect_true(preview.rollback_available == 1, "power rollback available");
    expect_true(wcscmp(preview.rec_id, L"WT-POWER-001") == 0
                    || wcscmp(preview.rec_id, L"WT-POWER-002") == 0,
                "power rec id");

    /* Already-on-target still OK with would_mutate=0 when re-previewing current. */
    WT_PowerInfo cur;
    if (wt_collect_power_info(&cur) == WT_OK && cur.scheme != WT_POWER_UNKNOWN) {
        expect_int(wt_apply_preview_power(cur.scheme, &preview), WT_OK,
                   "preview current plan");
        expect_int(preview.would_mutate, 0, "current plan no mutate");
    }

    memset(&req, 0, sizeof(req));
    req.rec_id = L"WT-POWER-001";
    expect_int(wt_apply_preview_from_request(&req, &preview), WT_OK,
               "preview from request power");
    expect_true(preview.summary[0] != '\0', "request summary");

    /* Phase 91: power-mode preview is applyable when the OS supports it. */
    req.rec_id = L"WT-POWER-MODE-001";
    {
        WT_Result pr = wt_apply_preview_from_request(&req, &preview);
        expect_true(wt_apply_spec_lookup(L"WT-POWER-MODE-001") != NULL,
                    "power-mode-001 in map");
        expect_true(pr == WT_OK || pr == WT_ERR_NOT_SUPPORTED,
                    "power-mode preview ok or unsupported");
        if (pr == WT_OK) {
            expect_true(wcsstr(preview.action_type, L"power_mode") != NULL ||
                            wcscmp(preview.action_type, L"power_mode_change") == 0,
                        "power-mode action type");
        }
    }

    req.rec_id = L"WT-MEMORY-001";
    expect_int(wt_apply_preview_from_request(&req, &preview),
               WT_ERR_NOT_SUPPORTED, "advisory preview");
    expect_int(preview.would_mutate, 0, "advisory no mutate");
    expect_int(preview.blocked, 1, "advisory blocked");

    req.rec_id = L"WT-STARTUP-DISABLE";
    req.target_id = NULL;
    expect_int(wt_apply_preview_from_request(&req, &preview),
               WT_ERR_INVALID_ARGUMENT, "startup disable needs target");

    /* Phase 84: measured startup impact is applyable, still needs a target. */
    req.rec_id = L"WT-STARTUP-001";
    req.target_id = NULL;
    expect_int(wt_apply_preview_from_request(&req, &preview),
               WT_ERR_INVALID_ARGUMENT, "startup-001 needs target");
    expect_true(wt_apply_spec_lookup(L"WT-STARTUP-001") != NULL,
                "startup-001 in apply map");
    expect_true(!wt_apply_is_advisory_rec_id(L"WT-STARTUP-001"),
                "startup-001 not advisory");

    /* Phase 85: high-impact startup delay is applyable, still needs a target. */
    req.rec_id = L"WT-STARTUP-002";
    req.target_id = NULL;
    expect_int(wt_apply_preview_from_request(&req, &preview),
               WT_ERR_INVALID_ARGUMENT, "startup-002 needs target");
    expect_true(wt_apply_spec_lookup(L"WT-STARTUP-002") != NULL,
                "startup-002 in apply map");
    expect_true(!wt_apply_is_advisory_rec_id(L"WT-STARTUP-002"),
                "startup-002 not advisory");
    expect_true(wt_apply_spec_lookup(L"WT-STARTUP-002")->kind ==
                    WT_APPLY_STARTUP_DELAY,
                "startup-002 is delay kind");

    req.rec_id = L"NOT-A-REAL-ID";
    expect_int(wt_apply_preview_from_request(&req, &preview), WT_ERR_NOT_FOUND,
               "unknown id");

    /* Phase 93: dry-run JSON includes nested rollback body (or null). */
    {
        wchar_t path[MAX_PATH];
        char buf[4096];
        FILE *f = NULL;
        size_t n;
        DWORD tmp_len;

        expect_int(wt_apply_preview_power(WT_POWER_HIGH_PERF, &preview), WT_OK,
                   "preview for json");
        tmp_len = GetTempPathW(ARRAYSIZE(path), path);
        expect_true(tmp_len > 0 && tmp_len < ARRAYSIZE(path), "temp path");
        if (tmp_len > 0 && tmp_len < ARRAYSIZE(path)) {
            StringCchCatW(path, ARRAYSIZE(path), L"wintune-preview-93.json");
            if (_wfopen_s(&f, path, L"wb+") == 0 && f != NULL) {
                wt_apply_preview_print_json(f, &preview);
                rewind(f);
                n = fread(buf, 1, sizeof(buf) - 1, f);
                buf[n] = '\0';
                fclose(f);
                DeleteFileW(path);
                expect_true(strstr(buf, "\"dry_run\": true") != NULL,
                            "json dry_run");
                expect_true(strstr(buf, "\"rollback\"") != NULL, "json rollback key");
                if (preview.rollback_available && !preview.blocked) {
                    expect_true(strstr(buf, "\"action_id\"") != NULL,
                                "json rollback action_id");
                    expect_true(strstr(buf, "\"previous_value\"") != NULL,
                                "json rollback previous_value");
                    expect_true(strstr(buf, "\"rollback_command\": null") != NULL,
                                "json rollback_command null until apply");
                } else {
                    expect_true(strstr(buf, "\"rollback\": null") != NULL,
                                "json rollback null when unavailable");
                }
            } else {
                expect_true(0, "open temp json");
            }
        }

        req.rec_id = L"WT-MEMORY-001";
        req.target_id = NULL;
        expect_int(wt_apply_preview_from_request(&req, &preview),
                   WT_ERR_NOT_SUPPORTED, "advisory for null rollback");
        tmp_len = GetTempPathW(ARRAYSIZE(path), path);
        if (tmp_len > 0 && tmp_len < ARRAYSIZE(path)) {
            StringCchCatW(path, ARRAYSIZE(path), L"wintune-preview-93b.json");
            if (_wfopen_s(&f, path, L"wb+") == 0 && f != NULL) {
                wt_apply_preview_print_json(f, &preview);
                rewind(f);
                n = fread(buf, 1, sizeof(buf) - 1, f);
                buf[n] = '\0';
                fclose(f);
                DeleteFileW(path);
                expect_true(strstr(buf, "\"rollback\": null") != NULL,
                            "advisory rollback null");
            } else {
                expect_true(0, "open temp json advisory");
            }
        }
    }

    if (g_failed) {
        fputs("apply preview tests failed\n", stderr);
        return 1;
    }
    fputs("apply preview tests passed\n", stdout);
    return 0;
}
