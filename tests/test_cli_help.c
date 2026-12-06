#include "cli/cli_help.h"
#include "cli/exit_codes.h"

#include <stdio.h>
#include <string.h>
#include <wchar.h>
#include <windows.h>

static int g_failed = 0;

static void expect_true(int cond, const char *label)
{
    if (!cond) {
        fprintf(stderr, "FAIL %s\n", label);
        g_failed = 1;
    }
}

int main(void)
{
    char path[MAX_PATH];
    char buf[8192];
    FILE *f = NULL;
    size_t n;
    DWORD tmp_len;

    expect_true(wt_cli_help_topic_known(L"scan") == 1, "scan known");
    expect_true(wt_cli_help_topic_known(L"APPLY") == 1, "apply case-insensitive");
    expect_true(wt_cli_help_topic_known(L"not-a-command") == 0, "unknown topic");
    expect_true(wt_cli_help_print_command(NULL, L"scan") == 2, "null out");
    expect_true(wt_cli_help_print_command(stdout, L"nope") == 2, "unknown print");

    {
        char opath[MAX_PATH];
        FILE *of = NULL;
        DWORD olen = GetTempPathA((DWORD)sizeof(opath), opath);
        expect_true(olen > 0 && olen < sizeof(opath), "overview temp path");
        if (olen > 0 && olen < sizeof(opath)) {
            strncat_s(opath, sizeof(opath), "wintune-help-overview.txt",
                      _TRUNCATE);
            if (fopen_s(&of, opath, "wb") == 0 && of != NULL) {
                wt_cli_help_print_overview(of);
                fclose(of);
                if (fopen_s(&of, opath, "rb") == 0 && of != NULL) {
                    n = fread(buf, 1, sizeof(buf) - 1, of);
                    buf[n] = '\0';
                    fclose(of);
                    expect_true(strstr(buf, "Read-only commands:") != NULL,
                                "overview read-only section");
                    expect_true(
                        strstr(buf, "Commands that can change the system:") !=
                            NULL,
                        "overview mutating section");
                    expect_true(strstr(buf, "scan") != NULL, "overview has scan");
                    expect_true(strstr(buf, "apply") != NULL,
                                "overview has apply");
                }
            }
            DeleteFileA(opath);
        }
    }

    tmp_len = GetTempPathA((DWORD)sizeof(path), path);
    expect_true(tmp_len > 0 && tmp_len < sizeof(path), "temp path");
    if (tmp_len > 0 && tmp_len < sizeof(path)) {
        strncat_s(path, sizeof(path), "wintune-help-test.txt", _TRUNCATE);
        if (fopen_s(&f, path, "wb") != 0) {
            f = NULL;
        }
        expect_true(f != NULL, "open help file");
        if (f != NULL) {
            expect_true(wt_cli_help_print_command(f, L"apply") == 0,
                        "print apply help");
            fclose(f);
            if (fopen_s(&f, path, "rb") != 0) {
                f = NULL;
            }
            expect_true(f != NULL, "reopen help file");
            if (f != NULL) {
                n = fread(buf, 1, sizeof(buf) - 1, f);
                buf[n] = '\0';
                fclose(f);
                expect_true(strstr(buf, "Mutates system: yes") != NULL,
                            "apply mutates yes");
                expect_true(strstr(buf, "Exit codes:") != NULL, "exit codes");
                expect_true(strstr(buf, "--dry-run") != NULL ||
                                strstr(buf, "--yes") != NULL,
                            "apply flags");
                expect_true(strstr(buf, "cancelled") != NULL, "common exits");
            }
        }
        DeleteFileA(path);

        if (fopen_s(&f, path, "wb") != 0) {
            f = NULL;
        }
        if (f != NULL) {
            expect_true(wt_cli_help_print_command(f, L"scan") == 0,
                        "print scan help");
            fclose(f);
            if (fopen_s(&f, path, "rb") == 0 && f != NULL) {
                n = fread(buf, 1, sizeof(buf) - 1, f);
                buf[n] = '\0';
                fclose(f);
                expect_true(strstr(buf, "Mutates system: no") != NULL,
                            "scan mutates no");
            }
            DeleteFileA(path);
        }
    }

    if (g_failed) {
        fputs("cli help tests failed\n", stderr);
        return 1;
    }
    fputs("cli help tests passed\n", stdout);
    return 0;
}
