#include "core/snooze.h"
#include "core/recommendations.h"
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
    wchar_t path[MAX_PATH];
    wchar_t backup[MAX_PATH];
    int had_backup = 0;
    WT_RecommendationList list;

    expect_int(wt_snooze_add(NULL, 7), WT_ERR_INVALID_ARGUMENT, "add null");
    expect_int(wt_snooze_add("", 7), WT_ERR_INVALID_ARGUMENT, "add empty");
    expect_true(wt_snooze_is_active(NULL) == 0, "active null");
    expect_true(wt_snooze_is_active("") == 0, "active empty");

    expect_true(wt_paths_snooze_file(path, ARRAYSIZE(path)) == WT_OK, "path");
    StringCchPrintfW(backup, ARRAYSIZE(backup), L"%s.bak-test", path);
    if (GetFileAttributesW(path) != INVALID_FILE_ATTRIBUTES) {
        if (CopyFileW(path, backup, FALSE)) {
            had_backup = 1;
        }
    }
    DeleteFileW(path);

    expect_int(wt_snooze_add("WT-TEST-SNOOZE-001", 7), WT_OK, "add");
    expect_true(wt_snooze_is_active("WT-TEST-SNOOZE-001") != 0, "active after add");
    expect_true(wt_snooze_is_active("wt-test-snooze-001") != 0, "active casefold");
    expect_true(wt_snooze_is_active("WT-OTHER-999") == 0, "other not active");

    memset(&list, 0, sizeof(list));
    list.count = 2;
    StringCchCopyA(list.items[0].id, sizeof(list.items[0].id),
                   "WT-TEST-SNOOZE-001");
    StringCchCopyA(list.items[1].id, sizeof(list.items[1].id), "WT-KEEP-001");
    wt_snooze_filter_recommendations(&list);
    expect_true(list.count == 1, "filter count");
    expect_true(strcmp(list.items[0].id, "WT-KEEP-001") == 0, "filter keeps");

    expect_int(wt_snooze_clear("WT-TEST-SNOOZE-001"), WT_OK, "clear one");
    expect_true(wt_snooze_is_active("WT-TEST-SNOOZE-001") == 0, "inactive after clear");

    expect_int(wt_snooze_add("WT-TEST-SNOOZE-002", 1), WT_OK, "add 2");
    expect_int(wt_snooze_clear(NULL), WT_OK, "clear all");
    expect_true(wt_snooze_is_active("WT-TEST-SNOOZE-002") == 0, "cleared all");

    DeleteFileW(path);
    if (had_backup) {
        MoveFileExW(backup, path, MOVEFILE_REPLACE_EXISTING);
    }

    if (g_failed) {
        fputs("snooze tests failed\n", stderr);
        return 1;
    }
    fputs("snooze tests passed\n", stdout);
    return 0;
}
