#include "actions/rollback.h"
#include "common/error.h"
#include "platform/paths.h"

#include <stdio.h>
#include <string.h>
#include <wchar.h>
#include <windows.h>
#include <strsafe.h>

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
    wchar_t id[48];
    wchar_t dir[MAX_PATH];
    wchar_t older[MAX_PATH];
    wchar_t newer[MAX_PATH];
    FILE *f;

    expect_int(wt_rollback_latest_id(NULL, 48), WT_ERR_INVALID_ARGUMENT,
               "null out");
    expect_int(wt_rollback_latest_id(id, 0), WT_ERR_INVALID_ARGUMENT,
               "zero cap");

    /* Seed two time-ordered fake records in the real rollback dir, then clean. */
    expect_true(wt_paths_rollback_dir(dir, ARRAYSIZE(dir)) == WT_OK, "dir");
    expect_true(wt_paths_ensure_dir(dir) == WT_OK, "ensure dir");

    StringCchPrintfW(older, ARRAYSIZE(older),
                     L"%s\\19990101-000000-001.json", dir);
    StringCchPrintfW(newer, ARRAYSIZE(newer),
                     L"%s\\20990101-000000-999.json", dir);

    if (_wfopen_s(&f, older, L"wb") == 0 && f != NULL) {
        fputs("{\"id\":\"19990101-000000-001\"}\n", f);
        fclose(f);
    } else {
        expect_true(0, "write older");
    }
    if (_wfopen_s(&f, newer, L"wb") == 0 && f != NULL) {
        fputs("{\"id\":\"20990101-000000-999\"}\n", f);
        fclose(f);
    } else {
        expect_true(0, "write newer");
    }

    expect_int(wt_rollback_latest_id(id, ARRAYSIZE(id)), WT_OK, "latest ok");
    expect_true(wcscmp(id, L"20990101-000000-999") == 0, "picks newest id");

    DeleteFileW(older);
    DeleteFileW(newer);

    if (g_failed) {
        fputs("rollback last tests failed\n", stderr);
        return 1;
    }
    fputs("rollback last tests passed\n", stdout);
    return 0;
}
