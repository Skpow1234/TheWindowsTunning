#include "core/confidence.h"
#include "core/report_model.h"
#include "common/error.h"

#include <stdio.h>
#include <string.h>

static int g_failed = 0;

static void expect_true(int cond, const char *msg)
{
    if (!cond) {
        fprintf(stderr, "FAIL: %s\n", msg);
        g_failed = 1;
    }
}

int main(void)
{
    WT_ScanReport rep;
    char basis[96];
    char low[40];
    int conf;

    wt_scan_report_init(&rep);
    rep.scan_sample_count = 1;
    rep.scan_sample_interval_ms = 1000;
    rep.cpu_ok = 1;
    rep.cpu.available = 1;
    rep.cpu.total_usage_percent = 90.0;
    rep.cpu_ok_samples = 1;
    rep.cpu_hot_samples = 1;
    rep.cpu_max_percent = 90.0;

    conf = wt_confidence_compute(&rep, WT_CONF_CPU, 75);
    expect_true(conf < 75, "single-sample CPU confidence penalized");
    expect_true(!wt_confidence_should_emit(&rep, WT_CONF_CPU, conf),
                "suppress single-sample CPU at 90%");

    wt_confidence_low_reason(&rep, WT_CONF_CPU, conf, low, sizeof(low));
    expect_true(strcmp(low, "one sample") == 0, "low reason one sample");
    wt_confidence_basis(&rep, WT_CONF_CPU, conf, basis, sizeof(basis));
    expect_true(strstr(basis, "low: one sample") != NULL,
                "basis explains one sample");

    rep.cpu.total_usage_percent = 96.0;
    rep.cpu_max_percent = 96.0;
    conf = wt_confidence_compute(&rep, WT_CONF_CPU, 75);
    expect_true(wt_confidence_should_emit(&rep, WT_CONF_CPU, conf),
                "allow extreme single-sample CPU >= 95%");

    rep.scan_sample_count = 5;
    rep.scan_sample_interval_ms = 1000;
    rep.cpu_ok_samples = 5;
    rep.cpu_hot_samples = 4;
    rep.cpu.total_usage_percent = 88.0;
    rep.cpu_max_percent = 92.0;
    conf = wt_confidence_compute(&rep, WT_CONF_CPU, 75);
    expect_true(conf > 75, "multi-sample CPU confidence boosted");
    expect_true(wt_confidence_should_emit(&rep, WT_CONF_CPU, conf),
                "emit multi-sample CPU");
    wt_confidence_low_reason(&rep, WT_CONF_CPU, conf, low, sizeof(low));
    expect_true(low[0] == '\0', "no low reason when confidence high");

    wt_confidence_basis(&rep, WT_CONF_CPU, conf, basis, sizeof(basis));
    expect_true(basis[0] != '\0', "basis non-empty");

    conf = wt_confidence_compute(&rep, WT_CONF_SNAPSHOT, 85);
    expect_true(conf == 85, "snapshot confidence unchanged");

    /* Phase 80: missing boot log. */
    wt_scan_report_init(&rep);
    rep.boot_ok = 0;
    rep.boot_result = WT_ERR_NOT_FOUND;
    conf = 60;
    wt_confidence_low_reason(&rep, WT_CONF_BOOT, conf, low, sizeof(low));
    expect_true(strcmp(low, "missing boot log") == 0, "low: missing boot log");
    wt_confidence_basis(&rep, WT_CONF_BOOT, conf, basis, sizeof(basis));
    expect_true(strstr(basis, "low: missing boot log") != NULL,
                "basis explains missing boot log");

    /* Phase 80: access denied on boot channel. */
    rep.boot_result = WT_ERR_ACCESS_DENIED;
    wt_confidence_low_reason(&rep, WT_CONF_BOOT, conf, low, sizeof(low));
    expect_true(strcmp(low, "access denied") == 0, "low: access denied");
    wt_confidence_basis(&rep, WT_CONF_BOOT, conf, basis, sizeof(basis));
    expect_true(strstr(basis, "low: access denied") != NULL,
                "basis explains access denied");

    /* Phase 138: boot history count drives confidence. */
    {
        int conf1;
        int conf4;
        wt_scan_report_init(&rep);
        rep.boot_ok = 1;
        rep.boot.history.count = 1;
        conf1 = wt_confidence_compute(&rep, WT_CONF_BOOT, 80);
        rep.boot.history.count = 4;
        conf4 = wt_confidence_compute(&rep, WT_CONF_BOOT, 80);
        expect_true(conf4 > conf1, "more boot history raises confidence");
        expect_true(wt_confidence_should_emit(&rep, WT_CONF_BOOT, conf4),
                    "emit WT-BOOT with multi-history confidence");
        wt_confidence_basis(&rep, WT_CONF_BOOT, conf4, basis, sizeof(basis));
        expect_true(strstr(basis, "boot history") != NULL,
                    "basis names boot history samples");
    }

    if (g_failed) {
        fputs("confidence tests failed\n", stderr);
        return 1;
    }
    fputs("confidence tests passed\n", stdout);
    return 0;
}
