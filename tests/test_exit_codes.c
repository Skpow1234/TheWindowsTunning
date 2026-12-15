#include "cli/exit_codes.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Phase 148: documented exit-code table (docs/json-schema.md, docs/fleet.md)
 * asserted against exit_codes.h / exit_codes.c. */

static int g_failed = 0;

static void expect_int(int got, int want, const char *label)
{
    if (got != want) {
        fprintf(stderr, "FAIL %s: got %d want %d\n", label, got, want);
        g_failed = 1;
    }
}

static void expect_str(const char *got, const char *want, const char *label)
{
    if (got == NULL || want == NULL || strcmp(got, want) != 0) {
        fprintf(stderr, "FAIL %s: got '%s' want '%s'\n",
                label, got ? got : "(null)", want ? want : "(null)");
        g_failed = 1;
    }
}

typedef struct {
    int code;
    const char *name;
} WT_DocExit;

static const WT_DocExit g_doc_exits[] = {
    {WT_EXIT_OK, "ok"},
    {WT_EXIT_USAGE, "usage"},
    {WT_EXIT_CANCELLED, "cancelled"},
    {WT_EXIT_ACCESS_DENIED, "access_denied"},
    {WT_EXIT_NOT_FOUND, "not_found"},
    {WT_EXIT_NOT_SUPPORTED, "not_supported"},
    {WT_EXIT_TIMEOUT, "timeout"},
    {WT_EXIT_THRESHOLD, "threshold"},
    {WT_EXIT_ERROR, "error"},
    {WT_EXIT_NOT_IMPLEMENTED, "not_implemented"},
};

int main(void)
{
    size_t i;

    expect_int(wt_exit_code_from_result(WT_OK), WT_EXIT_OK, "ok");
    expect_int(wt_exit_code_from_result(WT_ERR_INVALID_ARGUMENT), WT_EXIT_USAGE,
               "invalid_argument");
    expect_int(wt_exit_code_from_result(WT_ERR_CANCELLED), WT_EXIT_CANCELLED,
               "cancelled");
    expect_int(wt_exit_code_from_result(WT_ERR_ACCESS_DENIED),
               WT_EXIT_ACCESS_DENIED, "access_denied");
    expect_int(wt_exit_code_from_result(WT_ERR_NOT_FOUND), WT_EXIT_NOT_FOUND,
               "not_found");
    expect_int(wt_exit_code_from_result(WT_ERR_NOT_SUPPORTED),
               WT_EXIT_NOT_SUPPORTED, "not_supported");
    expect_int(wt_exit_code_from_result(WT_ERR_TIMEOUT), WT_EXIT_TIMEOUT,
               "timeout");
    expect_int(wt_exit_code_from_result(WT_ERR_WIN32), WT_EXIT_ERROR, "win32");
    expect_int(wt_exit_code_from_result(WT_ERR_UNKNOWN), WT_EXIT_ERROR, "unknown");

    expect_str(wt_result_code_name(WT_ERR_ACCESS_DENIED), "access_denied",
               "result code name");
    expect_str(wt_exit_code_name(WT_EXIT_CANCELLED), "cancelled",
               "exit code name");
    expect_str(wt_exit_code_name(WT_EXIT_THRESHOLD), "threshold",
               "fail-on exit code name");

    /* Numeric values match the documented automation table. */
    expect_int(WT_EXIT_OK, 0, "doc 0");
    expect_int(WT_EXIT_USAGE, 2, "doc 2");
    expect_int(WT_EXIT_CANCELLED, 10, "doc 10");
    expect_int(WT_EXIT_ACCESS_DENIED, 11, "doc 11");
    expect_int(WT_EXIT_NOT_FOUND, 12, "doc 12");
    expect_int(WT_EXIT_NOT_SUPPORTED, 13, "doc 13");
    expect_int(WT_EXIT_TIMEOUT, 14, "doc 14");
    expect_int(WT_EXIT_THRESHOLD, 15, "doc 15");
    expect_int(WT_EXIT_ERROR, 20, "doc 20");
    expect_int(WT_EXIT_NOT_IMPLEMENTED, 21, "doc 21");

    for (i = 0; i < sizeof(g_doc_exits) / sizeof(g_doc_exits[0]); ++i) {
        char label[64];
        snprintf(label, sizeof(label), "doc name %d", g_doc_exits[i].code);
        expect_str(wt_exit_code_name(g_doc_exits[i].code), g_doc_exits[i].name,
                   label);
    }

    if (g_failed) {
        fputs("exit_codes tests failed\n", stderr);
        return 1;
    }
    fputs("exit_codes tests passed\n", stdout);
    return 0;
}
