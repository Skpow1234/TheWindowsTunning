#include "core/recommendations.h"
#include "core/report_model.h"
#include "system/power.h"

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

static int list_has_id(const WT_RecommendationList *list, const char *id)
{
    if (list == NULL || id == NULL) {
        return 0;
    }
    for (size_t i = 0; i < list->count; ++i) {
        if (strcmp(list->items[i].id, id) == 0) {
            return 1;
        }
    }
    return 0;
}

static int reason_has_digit(const WT_RecommendationList *list, const char *id)
{
    size_t i;
    const char *p;

    if (list == NULL || id == NULL) {
        return 0;
    }
    for (i = 0; i < list->count; ++i) {
        if (strcmp(list->items[i].id, id) != 0) {
            continue;
        }
        for (p = list->items[i].reason; *p != '\0'; ++p) {
            if (*p >= '0' && *p <= '9') {
                return 1;
            }
        }
        return 0;
    }
    return 0;
}

int main(void)
{
    expect_true(strcmp(wt_severity_to_string(WT_SEVERITY_HIGH), "high") == 0,
                "severity high");
    expect_true(strcmp(wt_risk_to_string(WT_RISK_LOW), "low") == 0, "risk low");
    expect_true(wt_generate_recommendations(NULL, NULL) == WT_ERR_INVALID_ARGUMENT,
                "null args");

    WT_ScanReport report;
    WT_RecommendationList list;

    /* Healthy memory / CPU / disk — should not emit pressure IDs. */
    wt_scan_report_init(&report);
    report.memory_ok = 1;
    report.memory.total_physical_bytes = 32ULL * 1024ULL * 1024ULL * 1024ULL;
    report.memory.available_physical_bytes = 16ULL * 1024ULL * 1024ULL * 1024ULL;
    report.memory.used_percent = 50.0;
    report.cpu_ok = 1;
    report.cpu.available = 1;
    report.cpu.total_usage_percent = 10.0;
    report.disk_ok = 1;
    report.disk_active_ok = 1;
    report.disk_active_percent = 20.0;
    report.volume_count = 1;
    report.volumes[0].free_percent = 40.0;
    (void)wcscpy_s(report.volumes[0].root_path,
                   sizeof(report.volumes[0].root_path) / sizeof(wchar_t),
                   L"C:\\");
    report.power_ok = 0; /* skip live-ish power from machine */

    expect_true(wt_generate_recommendations(&report, &list) == WT_OK, "gen ok");
    expect_true(!list_has_id(&list, "WT-MEMORY-001"), "no memory pressure");
    expect_true(!list_has_id(&list, "WT-CPU-001"), "no cpu pressure");
    expect_true(!list_has_id(&list, "WT-DISK-001"), "no disk active pressure");

    /* Low available memory => WT-MEMORY-001 */
    wt_scan_report_init(&report);
    report.memory_ok = 1;
    report.memory.total_physical_bytes = 16ULL * 1024ULL * 1024ULL * 1024ULL;
    report.memory.available_physical_bytes = 1ULL * 1024ULL * 1024ULL * 1024ULL; /* ~6% */
    report.memory.used_percent = 94.0;
    expect_true(wt_generate_recommendations(&report, &list) == WT_OK, "gen mem");
    expect_true(list_has_id(&list, "WT-MEMORY-001"), "memory pressure id");
    expect_true(reason_has_digit(&list, "WT-MEMORY-001"),
                "memory reason has measured number");
    {
        size_t i;
        int basis_ok = 0;
        for (i = 0; i < list.count; ++i) {
            if (strcmp(list.items[i].id, "WT-MEMORY-001") == 0 &&
                list.items[i].confidence_basis[0] != '\0') {
                basis_ok = 1;
                break;
            }
        }
        expect_true(basis_ok, "memory confidence basis set");
    }

    /* High disk active => WT-DISK-001 (extreme single sample still allowed). */
    wt_scan_report_init(&report);
    report.disk_active_ok = 1;
    report.disk_active_percent = 95.0;
    report.disk_active_max_percent = 95.0;
    report.disk_active_ok_samples = 1;
    report.disk_active_hot_samples = 1;
    report.scan_sample_count = 1;
    expect_true(wt_generate_recommendations(&report, &list) == WT_OK, "gen disk");
    expect_true(list_has_id(&list, "WT-DISK-001"), "disk active id");
    expect_true(reason_has_digit(&list, "WT-DISK-001"),
                "disk reason has measured number");

    /* Mild single-sample disk must not fire (Phase 35). */
    wt_scan_report_init(&report);
    report.disk_active_ok = 1;
    report.disk_active_percent = 91.0;
    report.disk_active_max_percent = 91.0;
    report.disk_active_ok_samples = 1;
    report.disk_active_hot_samples = 1;
    report.scan_sample_count = 1;
    expect_true(wt_generate_recommendations(&report, &list) == WT_OK,
                "gen disk mild single");
    expect_true(!list_has_id(&list, "WT-DISK-001"), "no mild single-sample disk");

    /* One spike among many samples must not fire WT-DISK-001 (Phase 30). */
    wt_scan_report_init(&report);
    report.disk_active_ok = 1;
    report.disk_active_percent = 35.0;
    report.disk_active_max_percent = 95.0;
    report.disk_active_ok_samples = 5;
    report.disk_active_hot_samples = 1;
    report.scan_sample_count = 5;
    expect_true(wt_generate_recommendations(&report, &list) == WT_OK,
                "gen disk spike");
    expect_true(!list_has_id(&list, "WT-DISK-001"), "no disk one-spike alarm");

    /* Majority-hot samples fire even if average cooled below 90%. */
    wt_scan_report_init(&report);
    report.disk_active_ok = 1;
    report.disk_active_percent = 72.0;
    report.disk_active_max_percent = 96.0;
    report.disk_active_ok_samples = 3;
    report.disk_active_hot_samples = 2;
    report.scan_sample_count = 3;
    expect_true(wt_generate_recommendations(&report, &list) == WT_OK,
                "gen disk majority");
    expect_true(list_has_id(&list, "WT-DISK-001"), "disk majority-hot id");

    /* AC + Balanced => WT-POWER-001 */
    wt_scan_report_init(&report);
    report.power_ok = 1;
    report.power.on_ac = 1;
    report.power.scheme = WT_POWER_BALANCED;
    (void)wcscpy_s(report.power.active_name,
                   sizeof(report.power.active_name) / sizeof(wchar_t),
                   L"Balanced");
    report.power.processor_max_pct_ac = 100;
    expect_true(wt_generate_recommendations(&report, &list) == WT_OK, "gen power");
    expect_true(list_has_id(&list, "WT-POWER-001"), "power on AC id");
    expect_true(reason_has_digit(&list, "WT-POWER-001"),
                "power reason has measured number");

    /* Phase 32: single slow boot must not fire WT-BOOT-001. */
    wt_scan_report_init(&report);
    report.boot_ok = 1;
    report.boot.boot_duration_ms = 90000;
    report.boot.last_boot_kind = WT_BOOT_KIND_COLD;
    report.boot.history.count = 1;
    report.boot.history.entries[0].boot_duration_ms = 90000;
    report.boot.history.entries[0].kind = WT_BOOT_KIND_COLD;
    report.boot.history.slow_count = 1;
    report.boot.history.cold_count = 1;
    report.boot.history.avg_duration_ms = 90000;
    expect_true(wt_generate_recommendations(&report, &list) == WT_OK,
                "gen boot single");
    expect_true(!list_has_id(&list, "WT-BOOT-001"), "no single-boot WT-BOOT-001");

    /* Two slow boots in history => WT-BOOT-001. */
    wt_scan_report_init(&report);
    report.boot_ok = 1;
    report.boot.boot_duration_ms = 95000;
    report.boot.last_boot_kind = WT_BOOT_KIND_COLD;
    report.boot.history.count = 2;
    report.boot.history.entries[0].boot_duration_ms = 95000;
    report.boot.history.entries[0].kind = WT_BOOT_KIND_COLD;
    report.boot.history.entries[1].boot_duration_ms = 80000;
    report.boot.history.entries[1].kind = WT_BOOT_KIND_WARM;
    report.boot.history.slow_count = 2;
    report.boot.history.cold_count = 1;
    report.boot.history.warm_count = 1;
    report.boot.history.avg_duration_ms = 87500;
    expect_true(wt_generate_recommendations(&report, &list) == WT_OK,
                "gen boot pattern");
    expect_true(list_has_id(&list, "WT-BOOT-001"), "sustained slow boots");
    expect_true(reason_has_digit(&list, "WT-BOOT-001"),
                "boot reason has measured number");

    /* Phase 79: when live startup/task findings fire, publisher/signature attach. */
    {
        size_t i;
        wt_scan_report_init(&report);
        expect_true(wt_generate_recommendations(&report, &list) == WT_OK,
                    "gen live startup/task");
        for (i = 0; i < list.count; ++i) {
            const WT_Recommendation *r = &list.items[i];
            if (strcmp(r->id, "WT-STARTUP-002") != 0 &&
                strcmp(r->id, "WT-TASK-001") != 0) {
                continue;
            }
            expect_true(r->signature[0] != '\0',
                        "startup/task finding has signature field");
            expect_true(strstr(r->reason, "Publisher") != NULL,
                        "startup/task reason mentions Publisher");
        }
    }

    if (g_failed) {
        fputs("recommendations tests failed\n", stderr);
        return 1;
    }
    fputs("recommendations tests passed\n", stdout);
    return 0;
}
