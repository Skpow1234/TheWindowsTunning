#include "system/services.h"
#include "common/error.h"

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

int main(void)
{
    size_t count = 99;
    char sample[192];

    expect_int(wt_service_query_active_dependents(NULL, &count, sample,
                                                  sizeof(sample)),
               WT_ERR_INVALID_ARGUMENT, "null name");
    expect_int(wt_service_query_active_dependents(L"Spooler", NULL, sample,
                                                  sizeof(sample)),
               WT_ERR_INVALID_ARGUMENT, "null count");
    expect_int(wt_service_query_active_dependents(
                   L"__wintune_no_such_service__", &count, sample,
                   sizeof(sample)),
               WT_ERR_NOT_FOUND, "missing service");

    /* Spooler usually exists; dependent count may be 0 or more. */
    {
        WT_Result r = wt_service_query_active_dependents(L"Spooler", &count,
                                                         sample, sizeof(sample));
        expect_true(r == WT_OK || r == WT_ERR_NOT_FOUND || r == WT_ERR_ACCESS_DENIED,
                    "spooler query soft-ok");
        if (r == WT_OK) {
            if (count > 0) {
                expect_true(sample[0] != '\0', "sample when deps > 0");
            }
            printf("Spooler active dependents: %zu", count);
            if (sample[0] != '\0') {
                printf(" (%s)", sample);
            }
            printf("\n");
        }
    }

    /* RpcSs often has many dependents; access may be denied without admin. */
    {
        WT_Result r = wt_service_query_active_dependents(L"RpcSs", &count, sample,
                                                         sizeof(sample));
        if (r == WT_OK) {
            expect_true(count > 0, "rpcss has active dependents");
            expect_true(sample[0] != '\0', "rpcss sample names");
            printf("RpcSs active dependents: %zu (%s)\n", count, sample);
        } else {
            printf("RpcSs dependents query skipped (%s)\n",
                   wt_result_to_string(r));
            expect_true(r == WT_ERR_ACCESS_DENIED || r == WT_ERR_NOT_FOUND ||
                            r == WT_ERR_WIN32,
                        "rpcss query soft-fail only");
        }
    }

    if (g_failed) {
        fputs("service dependents tests failed\n", stderr);
        return 1;
    }
    fputs("service dependents tests passed\n", stdout);
    return 0;
}
