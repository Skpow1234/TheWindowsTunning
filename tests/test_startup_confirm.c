#include "system/startup.h"
#include "system/file_identity.h"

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

int main(void)
{
    WT_StartupEntry e;
    char detail[512];

    memset(&e, 0, sizeof(e));
    wcscpy_s(e.name, 128, L"DemoApp");
    wcscpy_s(e.command, 512, L"C:\\Apps\\demo.exe");
    wcscpy_s(e.identity.path, MAX_PATH, L"C:\\Apps\\demo.exe");
    wcscpy_s(e.identity.publisher, 128, L"Demo Publisher");
    e.identity.origin = WT_ORIGIN_THIRD_PARTY;
    e.identity.signature = WT_SIG_SIGNED;
    e.measured_available = 1;
    e.measured_ms = 4200;
    e.impact_score = 72;

    wt_startup_format_confirm_detail(&e, detail, sizeof(detail));
    expect_true(strstr(detail, "Publisher:") != NULL, "has publisher line");
    expect_true(strstr(detail, "Demo Publisher") != NULL, "publisher name");
    expect_true(strstr(detail, "third-party") != NULL, "origin");
    expect_true(strstr(detail, "Path:") != NULL, "has path line");
    expect_true(strstr(detail, "C:\\Apps\\demo.exe") != NULL ||
                    strstr(detail, "C:/Apps/demo.exe") != NULL ||
                    strstr(detail, "demo.exe") != NULL,
                "path value");
    expect_true(strstr(detail, "Measured login impact:") != NULL,
                "has measured line");
    expect_true(strstr(detail, "4200") != NULL, "measured ms");

    /* No publisher / no measured: still formats calmly. */
    memset(&e, 0, sizeof(e));
    wcscpy_s(e.command, 512, L"C:\\Temp\\tool.exe");
    e.identity.signature = WT_SIG_UNSIGNED;
    e.identity.origin = WT_ORIGIN_UNKNOWN;
    e.impact_score = 65;
    wt_startup_format_confirm_detail(&e, detail, sizeof(detail));
    expect_true(strstr(detail, "Publisher:") != NULL, "unknown publisher line");
    expect_true(strstr(detail, "Path:") != NULL, "fallback path line");
    expect_true(strstr(detail, "impact score 65/100") != NULL,
                "score fallback");

    /* Enrich is best-effort and must not crash. */
    wt_startup_enrich_confirm_context(&e);
    wt_startup_enrich_confirm_context(NULL);
    wt_startup_format_confirm_detail(NULL, detail, sizeof(detail));
    expect_true(detail[0] == '\0', "null entry empty detail");

    if (g_failed) {
        fputs("startup confirm tests failed\n", stderr);
        return 1;
    }
    fputs("startup confirm tests passed\n", stdout);
    return 0;
}
