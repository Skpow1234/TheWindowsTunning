#include "core/recommendations.h"
#include "core/confidence.h"
#include "core/impact_score.h"
#include "core/snooze.h"
#include "system/power.h"
#include "system/boot.h"
#include "system/updates.h"
#include "system/blockers.h"
#include "system/startup.h"
#include "system/tasks.h"
#include "system/file_identity.h"
#include "system/uninstall.h"
#include "system/storage_health.h"
#include "system/reliability.h"
#include "system/maintenance.h"

#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

/* Thresholds are intentionally simple and explicit so recommendations are
 * deterministic and easy to justify. */
#define WT_MEM_AVAIL_HIGH_PCT    10.0  /* < this available => HIGH severity */
#define WT_MEM_AVAIL_MED_PCT     20.0  /* < this available => MEDIUM severity */
#define WT_MEM_COMMIT_HIGH_PCT   90.0
#define WT_MEM_COMMIT_MED_PCT    85.0
#define WT_MEM_HARD_FAULT_HIGH   200.0 /* Pages Input/sec */
#define WT_DISK_ACTIVE_PCT       90.0
#define WT_DISK_FREE_HIGH_PCT    5.0
#define WT_DISK_FREE_MED_PCT     10.0
#define WT_DISK_THRU_HIGH_BPS    (50.0 * 1024.0 * 1024.0) /* 50 MB/s */
#define WT_DISK_THRU_MED_BPS     (20.0 * 1024.0 * 1024.0)
#define WT_DISK_QUEUE_HIGH       4.0
#define WT_CPU_BUSY_PCT          85.0
#define WT_BOOT_SLOW_MS          60000u
#define WT_BOOT_APP_SLOW_MS      3000u

static int wt_startup_is_systemish(const WT_StartupEntry *e);

static int wt_wcs_contains_i(const wchar_t *hay, const wchar_t *needle)
{
    size_t nlen;
    if (hay == NULL || needle == NULL || needle[0] == L'\0') {
        return 0;
    }
    nlen = wcslen(needle);
    for (const wchar_t *p = hay; *p != L'\0'; ++p) {
        if (_wcsnicmp(p, needle, nlen) == 0) {
            return 1;
        }
    }
    return 0;
}

const char *wt_severity_to_string(WT_Severity severity)
{
    switch (severity) {
    case WT_SEVERITY_INFO:     return "info";
    case WT_SEVERITY_LOW:      return "low";
    case WT_SEVERITY_MEDIUM:   return "medium";
    case WT_SEVERITY_HIGH:     return "high";
    case WT_SEVERITY_CRITICAL: return "critical";
    default:                   return "info";
    }
}

const char *wt_risk_to_string(WT_Risk risk)
{
    switch (risk) {
    case WT_RISK_NONE:   return "none";
    case WT_RISK_LOW:    return "low";
    case WT_RISK_MEDIUM: return "medium";
    case WT_RISK_HIGH:   return "high";
    default:             return "none";
    }
}

static WT_Recommendation *wt_rec_add(WT_RecommendationList *list)
{
    if (list->count >= WT_MAX_RECOMMENDATIONS) {
        return NULL;
    }
    WT_Recommendation *r = &list->items[list->count++];
    memset(r, 0, sizeof(*r));
    r->severity = WT_SEVERITY_INFO;
    r->risk = WT_RISK_NONE;
    r->confidence_percent = 80;
    return r;
}

static void wt_str_set(char *dst, size_t cap, const char *src)
{
    strncpy_s(dst, cap, src, _TRUNCATE);
}

/* Phase 79: attach publisher + Authenticode status when known. */
static void wt_rec_attach_file_identity(WT_Recommendation *r,
                                       const WT_FileIdentity *id)
{
    if (r == NULL) {
        return;
    }
    r->publisher[0] = '\0';
    r->signature[0] = '\0';
    if (id == NULL) {
        return;
    }
    if (id->publisher[0] != L'\0') {
        WideCharToMultiByte(CP_UTF8, 0, id->publisher, -1, r->publisher,
                            (int)sizeof(r->publisher), NULL, NULL);
        r->publisher[sizeof(r->publisher) - 1] = '\0';
    }
    wt_str_set(r->signature, sizeof(r->signature),
               wt_signature_status_name(id->signature));
}

/* Compact provenance clause for reason text (never claims malware). */
static void wt_rec_format_publisher_clause(const WT_FileIdentity *id,
                                           char *out, size_t out_cap)
{
    char publisher_utf8[96];

    if (out == NULL || out_cap == 0) {
        return;
    }
    out[0] = '\0';
    if (id == NULL) {
        return;
    }
    publisher_utf8[0] = '\0';
    if (id->publisher[0] != L'\0') {
        WideCharToMultiByte(CP_UTF8, 0, id->publisher, -1, publisher_utf8,
                            (int)sizeof(publisher_utf8), NULL, NULL);
        publisher_utf8[sizeof(publisher_utf8) - 1] = '\0';
    }
    if (publisher_utf8[0] != '\0') {
        snprintf(out, out_cap, "Publisher \"%s\" (%s)", publisher_utf8,
                 wt_signature_status_name(id->signature));
    } else {
        snprintf(out, out_cap, "Publisher unknown (%s)",
                 wt_signature_status_name(id->signature));
    }
}

static void wt_rec_set_confidence(WT_Recommendation *r, const WT_ScanReport *rep,
                                  WT_ConfMetric metric, int base)
{
    if (r == NULL) {
        return;
    }
    r->confidence_percent = wt_confidence_compute(rep, metric, base);
    wt_confidence_basis(rep, metric, r->confidence_percent, r->confidence_basis,
                        sizeof(r->confidence_basis));
}

/* Phase 80: when measured boot data is missing, name why confidence is lower. */
static void wt_rec_set_impact_basis(WT_Recommendation *r,
                                    const WT_ScanReport *report,
                                    int measured_available)
{
    if (r == NULL) {
        return;
    }
    if (measured_available) {
        wt_str_set(r->confidence_basis, sizeof(r->confidence_basis),
                   "impact score + measured login delay");
        return;
    }
    if (report != NULL && report->boot_result == WT_ERR_ACCESS_DENIED) {
        wt_str_set(r->confidence_basis, sizeof(r->confidence_basis),
                   "impact score (low: access denied)");
    } else if (report != NULL && !report->boot_ok) {
        wt_str_set(r->confidence_basis, sizeof(r->confidence_basis),
                   "impact score (low: missing boot log)");
    } else {
        wt_str_set(r->confidence_basis, sizeof(r->confidence_basis),
                   "impact score (publisher/heuristic/runtime)");
    }
}

static void wt_check_power(const WT_ScanReport *rep, WT_RecommendationList *out)
{
    if (!rep->power_ok) {
        return;
    }
    const WT_PowerInfo *p = &rep->power;

    if (p->on_ac == 1 &&
        p->scheme != WT_POWER_HIGH_PERF && p->scheme != WT_POWER_ULTIMATE) {
        WT_Recommendation *r = wt_rec_add(out);
        if (r == NULL) return;
        wt_str_set(r->id, sizeof(r->id), "WT-POWER-001");
        wt_str_set(r->title, sizeof(r->title),
                   "Use a higher-performance power plan while plugged in");
        if (p->processor_max_pct_ac >= 0) {
            snprintf(r->reason, sizeof(r->reason),
                     "On AC power with the '%s' plan (processor maximum "
                     "state %d%%). While plugged in, the High performance "
                     "plan can improve responsiveness for compiling, gaming, "
                     "or other heavy workloads.",
                     wt_power_scheme_name(p->scheme), p->processor_max_pct_ac);
        } else {
            snprintf(r->reason, sizeof(r->reason),
                     "On AC power with the '%s' plan (not High performance or "
                     "Ultimate). While plugged in, the High performance plan "
                     "can improve responsiveness for compiling, gaming, or "
                     "other heavy workloads.",
                     wt_power_scheme_name(p->scheme));
        }
        wt_str_set(r->action, sizeof(r->action), "wintune apply WT-POWER-001");
        r->severity = (p->scheme == WT_POWER_POWER_SAVER)
                          ? WT_SEVERITY_MEDIUM : WT_SEVERITY_LOW;
        r->risk = WT_RISK_LOW;
        r->requires_admin = 0;
        r->rollback_available = 1;
        wt_rec_set_confidence(r, rep, WT_CONF_SNAPSHOT, 85);
    } else if (p->on_ac == 0 &&
               (p->scheme == WT_POWER_HIGH_PERF || p->scheme == WT_POWER_ULTIMATE)) {
        WT_Recommendation *r = wt_rec_add(out);
        if (r == NULL) return;
        wt_str_set(r->id, sizeof(r->id), "WT-POWER-002");
        wt_str_set(r->title, sizeof(r->title),
                   "Consider a balanced power plan on battery");
        if (p->battery_percent >= 0) {
            snprintf(r->reason, sizeof(r->reason),
                     "Running on battery at %d%% with the '%s' plan. A "
                     "Balanced plan can extend battery life with little "
                     "impact on everyday tasks.",
                     p->battery_percent, wt_power_scheme_name(p->scheme));
        } else {
            snprintf(r->reason, sizeof(r->reason),
                     "Running on battery with the '%s' plan. A Balanced plan "
                     "can extend battery life with little impact on everyday "
                     "tasks.",
                     wt_power_scheme_name(p->scheme));
        }
        wt_str_set(r->action, sizeof(r->action), "wintune apply WT-POWER-002");
        r->severity = WT_SEVERITY_LOW;
        r->risk = WT_RISK_LOW;
        r->requires_admin = 0;
        r->rollback_available = 1;
        wt_rec_set_confidence(r, rep, WT_CONF_SNAPSHOT, 80);
    }

    /* Phase 29: plan may intentionally limit processor max state. */
    if (p->processor_capped) {
        int cap = (p->on_ac == 1) ? p->processor_max_pct_ac
                                  : p->processor_max_pct_dc;
        WT_Recommendation *r = wt_rec_add(out);
        if (r != NULL) {
            wt_str_set(r->id, sizeof(r->id), "WT-POWER-003");
            wt_str_set(r->title, sizeof(r->title),
                       "Current power plan caps processor performance");
            snprintf(r->reason, sizeof(r->reason),
                     "The active '%s' plan sets processor maximum state to "
                     "%d%% for the current power source (%s). That can make "
                     "the machine feel slower under load. Switching to "
                     "Balanced or High performance (when plugged in) raises "
                     "the cap using an existing Windows plan.",
                     wt_power_scheme_name(p->scheme),
                     cap >= 0 ? cap : 0,
                     p->on_ac == 1 ? "AC" : "battery");
            if (p->on_ac == 1) {
                wt_str_set(r->action, sizeof(r->action),
                           "wintune apply WT-POWER-001");
                r->rollback_available = 1;
            } else {
                wt_str_set(r->action, sizeof(r->action),
                           "Review power plan; use Balanced if on High performance.");
                r->rollback_available = 0;
            }
            r->severity = WT_SEVERITY_INFO;
            r->risk = WT_RISK_LOW;
            r->requires_admin = 0;
            wt_rec_set_confidence(r, rep, WT_CONF_SNAPSHOT, 80);
        }
    }

    /* High discharge rate while on battery (signed mW; negative = drain). */
    if (p->on_ac == 0 && p->rate_ok && p->discharging == 1 &&
        p->rate_mw <= -20000) {
        WT_Recommendation *r = wt_rec_add(out);
        if (r != NULL) {
            double watts = (-(double)p->rate_mw) / 1000.0;
            wt_str_set(r->id, sizeof(r->id), "WT-POWER-004");
            wt_str_set(r->title, sizeof(r->title),
                       "Battery is discharging quickly");
            if (p->estimated_seconds > 0) {
                snprintf(r->reason, sizeof(r->reason),
                         "Battery discharge is about %.1f W. Estimated time "
                         "remaining at this rate is roughly %d minutes. Heavy "
                         "CPU/GPU work, bright displays, or High performance "
                         "plans increase drain. WinTune does not change fans "
                         "or firmware.",
                         watts, p->estimated_seconds / 60);
            } else {
                snprintf(r->reason, sizeof(r->reason),
                         "Battery discharge is about %.1f W. Heavy CPU/GPU "
                         "work or a High performance plan can increase drain. "
                         "WinTune does not change fans or firmware.",
                         watts);
            }
            wt_str_set(r->action, sizeof(r->action),
                       "Reduce load or switch to Balanced/Power saver on battery.");
            r->severity = WT_SEVERITY_LOW;
            r->risk = WT_RISK_NONE;
            r->requires_admin = 0;
            r->rollback_available = 0;
            wt_rec_set_confidence(r, rep, WT_CONF_SNAPSHOT, 70);
        }
    }
}

static void wt_check_memory(const WT_ScanReport *rep, WT_RecommendationList *out)
{
    int conf;
    if (!rep->memory_ok || rep->memory.total_physical_bytes == 0) {
        return;
    }
    double avail_pct = (double)rep->memory.available_physical_bytes * 100.0 /
                       (double)rep->memory.total_physical_bytes;
    if (avail_pct >= WT_MEM_AVAIL_MED_PCT) {
        return;
    }

    /* Multi-sample: prefer sustained pressure when we have sample stats. */
    if (rep->memory_ok_samples > 1u &&
        rep->memory_pressure_samples * 2u <= rep->memory_ok_samples &&
        avail_pct >= WT_MEM_AVAIL_HIGH_PCT) {
        return;
    }

    conf = wt_confidence_compute(rep, WT_CONF_MEMORY, 90);
    if (!wt_confidence_should_emit(rep, WT_CONF_MEMORY, conf)) {
        return;
    }

    WT_Recommendation *r = wt_rec_add(out);
    if (r == NULL) return;
    wt_str_set(r->id, sizeof(r->id), "WT-MEMORY-001");
    wt_str_set(r->title, sizeof(r->title), "Physical memory is running low");
    snprintf(r->reason, sizeof(r->reason),
             "Only %.1f%% of physical memory is available (%.1f%% used). Low "
             "available memory can cause paging and slowdowns.",
             avail_pct, rep->memory.used_percent);
    wt_str_set(r->action, sizeof(r->action),
               "Close or delay memory-heavy apps; review 'wintune top' / "
               "'wintune memory'.");
    r->severity = (avail_pct < WT_MEM_AVAIL_HIGH_PCT)
                      ? WT_SEVERITY_HIGH : WT_SEVERITY_MEDIUM;
    r->risk = WT_RISK_NONE;
    r->requires_admin = 0;
    r->rollback_available = 0;
    wt_rec_set_confidence(r, rep, WT_CONF_MEMORY, 90);
}

static void wt_check_memory_commit(const WT_ScanReport *rep,
                                   WT_RecommendationList *out)
{
    WT_Recommendation *r;
    double commit_pct;

    if (!rep->memory_ok || !rep->memory.commit_ok ||
        rep->memory.commit_limit_bytes == 0) {
        return;
    }
    commit_pct = rep->memory.commit_percent;
    if (commit_pct < WT_MEM_COMMIT_MED_PCT) {
        return;
    }

    r = wt_rec_add(out);
    if (r == NULL) {
        return;
    }
    wt_str_set(r->id, sizeof(r->id), "WT-MEMORY-002");
    wt_str_set(r->title, sizeof(r->title), "Commit charge is high");
    snprintf(r->reason, sizeof(r->reason),
             "System commit charge is %.1f%% of the commit limit "
             "(%llu / %llu bytes; peak %llu). High commit means Windows may "
             "page heavily; this is not fixed by \"RAM cleaners\".",
             commit_pct,
             (unsigned long long)rep->memory.commit_total_bytes,
             (unsigned long long)rep->memory.commit_limit_bytes,
             (unsigned long long)rep->memory.commit_peak_bytes);
    wt_str_set(r->action, sizeof(r->action),
               "Close or delay commit-heavy apps; review 'wintune memory' and "
               "'wintune top'. Never empty working sets as an optimization.");
    r->severity = (commit_pct >= WT_MEM_COMMIT_HIGH_PCT) ? WT_SEVERITY_HIGH
                                                         : WT_SEVERITY_MEDIUM;
    r->risk = WT_RISK_NONE;
    r->requires_admin = 0;
    r->rollback_available = 0;
    r->confidence_percent = 88;
    wt_str_set(r->confidence_basis, sizeof(r->confidence_basis),
               "GetPerformanceInfo CommitTotal/Limit");
}

static void wt_check_memory_hard_faults(const WT_ScanReport *rep,
                                        WT_RecommendationList *out)
{
    WT_Recommendation *r;
    WT_MemoryMetrics m;
    double avail_pct = 100.0;

    if (!rep->memory_ok) {
        return;
    }
    m = rep->memory;
    if (!m.hard_faults_ok) {
        /* One short Pages Input/sec sample for recommend/doctor. */
        if (wt_collect_memory_metrics_ex(&m, 400) != WT_OK || !m.hard_faults_ok) {
            return;
        }
    }
    if (m.hard_faults_per_sec < WT_MEM_HARD_FAULT_HIGH) {
        return;
    }
    /* Only warn when also under some memory/commit pressure. */
    if (m.total_physical_bytes > 0) {
        avail_pct = (double)m.available_physical_bytes * 100.0 /
                    (double)m.total_physical_bytes;
    }
    if (m.commit_ok && m.commit_percent < WT_MEM_COMMIT_MED_PCT &&
        avail_pct >= WT_MEM_AVAIL_MED_PCT) {
        return;
    }

    r = wt_rec_add(out);
    if (r == NULL) {
        return;
    }
    wt_str_set(r->id, sizeof(r->id), "WT-MEMORY-003");
    wt_str_set(r->title, sizeof(r->title), "High hard-fault (paging) rate");
    if (m.commit_ok) {
        snprintf(r->reason, sizeof(r->reason),
                 "Memory Pages Input/sec is about %.0f while available memory "
                 "is %.1f%% and commit charge is %.1f%%. Sustained hard faults "
                 "mean the disk is serving page traffic, which feels like "
                 "system slowness.",
                 m.hard_faults_per_sec, avail_pct, m.commit_percent);
    } else {
        snprintf(r->reason, sizeof(r->reason),
                 "Memory Pages Input/sec is about %.0f while available memory "
                 "is %.1f%%. Sustained hard faults mean the disk is serving "
                 "page traffic, which feels like system slowness.",
                 m.hard_faults_per_sec, avail_pct);
    }
    wt_str_set(r->action, sizeof(r->action),
               "Reduce concurrent heavy apps; wait for scans/backups to "
               "finish. Run: wintune memory. WinTune never trims working sets.");
    r->severity = WT_SEVERITY_MEDIUM;
    r->risk = WT_RISK_NONE;
    r->confidence_percent = 75;
    wt_str_set(r->confidence_basis, sizeof(r->confidence_basis),
               "PDH Memory\\Pages Input/sec");
}

static const WT_DiskVolumeMetrics *wt_hottest_volume(const WT_ScanReport *rep)
{
    const WT_DiskVolumeMetrics *hot = NULL;
    if (rep == NULL || !rep->disk_ok) {
        return NULL;
    }
    for (size_t i = 0; i < rep->volume_count; ++i) {
        const WT_DiskVolumeMetrics *v = &rep->volumes[i];
        if (!v->activity_ok) {
            continue;
        }
        if (hot == NULL || v->active_percent > hot->active_percent) {
            hot = v;
        }
    }
    return hot;
}

/* Phase 30: fire on sustained pressure, not a single spike.
 * Sustained = average >= threshold, or a strict majority of successful
 * samples were hot. Single-sample / unset counters keep prior behavior. */
static int wt_disk_sustained_hot(const WT_ScanReport *rep)
{
    unsigned int ok;
    unsigned int hot;

    if (!rep->disk_active_ok) {
        return 0;
    }

    ok = rep->disk_active_ok_samples;
    hot = rep->disk_active_hot_samples;
    if (ok == 0u) {
        return rep->disk_active_percent >= WT_DISK_ACTIVE_PCT;
    }
    if (rep->disk_active_percent >= WT_DISK_ACTIVE_PCT) {
        return 1;
    }
    return (hot * 2u) > ok;
}

static int wt_disk_active_confidence(const WT_ScanReport *rep, int base_single,
                                     int base_multi)
{
    int base = (rep->scan_sample_count <= 1 ||
                rep->disk_active_ok_samples <= 1u)
                   ? base_single
                   : base_multi;
    return wt_confidence_compute(rep, WT_CONF_DISK, base);
}

static void wt_disk_sample_suffix(const WT_ScanReport *rep, char *buf,
                                  size_t buf_sz)
{
    unsigned int ok = rep->disk_active_ok_samples;
    unsigned int hot = rep->disk_active_hot_samples;

    buf[0] = '\0';
    if (ok == 0u) {
        return;
    }
    if (rep->disk_active_max_percent >= 0.0 && ok > 1u) {
        snprintf(buf, buf_sz,
                 " Across %u samples: average %.0f%%, peak %.0f%%, %u of %u "
                 "above %.0f%%.",
                 ok, rep->disk_active_percent, rep->disk_active_max_percent,
                 hot, ok, WT_DISK_ACTIVE_PCT);
    } else if (ok > 1u) {
        snprintf(buf, buf_sz,
                 " Across %u samples: average %.0f%%, %u of %u above %.0f%%.",
                 ok, rep->disk_active_percent, hot, ok, WT_DISK_ACTIVE_PCT);
    }
}

static void wt_check_disk(const WT_ScanReport *rep, WT_RecommendationList *out)
{
    double thru = 0.0;
    char sample_note[192];

    if (rep->disk_throughput_ok) {
        if (rep->disk_read_bytes_per_sec > 0.0) {
            thru += rep->disk_read_bytes_per_sec;
        }
        if (rep->disk_write_bytes_per_sec > 0.0) {
            thru += rep->disk_write_bytes_per_sec;
        }
    }

    const WT_DiskVolumeMetrics *hot = wt_hottest_volume(rep);
    int total_hot = wt_disk_sustained_hot(rep);
    int volume_hot =
        (hot != NULL && hot->activity_ok &&
         hot->active_percent >= WT_DISK_ACTIVE_PCT);

    wt_disk_sample_suffix(rep, sample_note, sizeof(sample_note));

    if (total_hot) {
        int dconf = wt_disk_active_confidence(rep, 70, 80);
        if (!wt_confidence_should_emit(rep, WT_CONF_DISK, dconf)) {
            total_hot = 0; /* suppress noisy single-sample disk alarm */
        }
    }

    if (total_hot) {
        WT_Recommendation *r = wt_rec_add(out);
        if (r != NULL) {
            wt_str_set(r->id, sizeof(r->id), "WT-DISK-001");
            wt_str_set(r->title, sizeof(r->title), "Disk activity is very high");
            if (hot != NULL && hot->activity_ok &&
                rep->disk_throughput_ok && thru >= WT_DISK_THRU_MED_BPS) {
                snprintf(r->reason, sizeof(r->reason),
                         "Physical disk active time averaged %.0f%% (hottest "
                         "volume %c: at %.0f%%) with about %.1f MB/s combined "
                         "throughput (%.1f MB/s read, %.1f MB/s write)."
                         "%s Sustained load often comes from antivirus scans, "
                         "search indexing, or backups.",
                         rep->disk_active_percent, (char)hot->root_path[0],
                         hot->active_percent, thru / (1024.0 * 1024.0),
                         rep->disk_read_bytes_per_sec / (1024.0 * 1024.0),
                         rep->disk_write_bytes_per_sec / (1024.0 * 1024.0),
                         sample_note);
                r->confidence_percent =
                    wt_disk_active_confidence(rep, 75, 85);
            } else if (hot != NULL && hot->activity_ok) {
                snprintf(r->reason, sizeof(r->reason),
                         "Physical disk active time averaged %.0f%%; volume "
                         "%c: was about %.0f%% active."
                         "%s Sustained high disk usage often comes from "
                         "antivirus scans, search indexing, or backups.",
                         rep->disk_active_percent, (char)hot->root_path[0],
                         hot->active_percent, sample_note);
                r->confidence_percent =
                    wt_disk_active_confidence(rep, 70, 80);
            } else if (rep->disk_throughput_ok && thru >= WT_DISK_THRU_MED_BPS) {
                snprintf(r->reason, sizeof(r->reason),
                         "Physical disk active time averaged %.0f%% with about "
                         "%.1f MB/s combined throughput (%.1f MB/s read, "
                         "%.1f MB/s write)."
                         "%s Sustained load often comes from antivirus scans, "
                         "search indexing, or backups.",
                         rep->disk_active_percent,
                         thru / (1024.0 * 1024.0),
                         rep->disk_read_bytes_per_sec / (1024.0 * 1024.0),
                         rep->disk_write_bytes_per_sec / (1024.0 * 1024.0),
                         sample_note);
                r->confidence_percent =
                    wt_disk_active_confidence(rep, 75, 85);
            } else {
                snprintf(r->reason, sizeof(r->reason),
                         "Physical disk active time averaged %.0f%%."
                         "%s Sustained high disk usage often comes from "
                         "antivirus scans, search indexing, or backups.",
                         rep->disk_active_percent, sample_note);
                r->confidence_percent =
                    wt_disk_active_confidence(rep, 70, 80);
            }
            wt_confidence_basis(rep, WT_CONF_DISK, r->confidence_percent,
                                r->confidence_basis, sizeof(r->confidence_basis));
            wt_str_set(r->action, sizeof(r->action),
                       "Review disk-heavy processes; let scans/indexing finish.");
            r->severity = WT_SEVERITY_MEDIUM;
            r->risk = WT_RISK_NONE;
        }
    } else if (volume_hot) {
        /* One volume is saturated while system total is not (Phase 26). */
        WT_Recommendation *r = wt_rec_add(out);
        if (r != NULL) {
            double v_thru = 0.0;
            if (hot->throughput_ok) {
                if (hot->read_bytes_per_sec > 0.0) {
                    v_thru += hot->read_bytes_per_sec;
                }
                if (hot->write_bytes_per_sec > 0.0) {
                    v_thru += hot->write_bytes_per_sec;
                }
            }
            wt_str_set(r->id, sizeof(r->id), "WT-DISK-004");
            wt_str_set(r->title, sizeof(r->title),
                       "One volume has very high disk activity");
            if (hot->throughput_ok && v_thru >= WT_DISK_THRU_MED_BPS) {
                snprintf(r->reason, sizeof(r->reason),
                         "Drive %c: LogicalDisk active time was %.0f%% with "
                         "about %.1f MB/s combined throughput, while overall "
                         "PhysicalDisk(_Total) was not as elevated. Pressure "
                         "may be localized to this volume.",
                         (char)hot->root_path[0], hot->active_percent,
                         v_thru / (1024.0 * 1024.0));
            } else {
                snprintf(r->reason, sizeof(r->reason),
                         "Drive %c: LogicalDisk active time was %.0f%% during "
                         "the sample, while overall PhysicalDisk(_Total) was "
                         "not as elevated. Pressure may be localized to this "
                         "volume (backups, installs, or large file copies).",
                         (char)hot->root_path[0], hot->active_percent);
            }
            wt_str_set(r->action, sizeof(r->action),
                       "Review activity on that volume; check top disk I/O.");
            r->severity = WT_SEVERITY_MEDIUM;
            r->risk = WT_RISK_NONE;
            r->confidence_percent = (rep->scan_sample_count > 1) ? 80 : 70;
            wt_confidence_basis(rep, WT_CONF_DISK, r->confidence_percent,
                                r->confidence_basis, sizeof(r->confidence_basis));
        }
    } else if (rep->disk_throughput_ok && thru >= WT_DISK_THRU_HIGH_BPS) {
        WT_Recommendation *r = wt_rec_add(out);
        if (r != NULL) {
            wt_str_set(r->id, sizeof(r->id), "WT-DISK-003");
            wt_str_set(r->title, sizeof(r->title),
                       "Disk throughput is high");
            if (rep->disk_queue_ok &&
                rep->disk_avg_queue_length >= WT_DISK_QUEUE_HIGH) {
                snprintf(r->reason, sizeof(r->reason),
                         "Physical disk throughput averaged about %.1f MB/s "
                         "(%.1f MB/s read, %.1f MB/s write) during the sample; "
                         "average queue length was %.1f. This is normal under "
                         "heavy I/O but worth reviewing if unexpected.",
                         thru / (1024.0 * 1024.0),
                         rep->disk_read_bytes_per_sec / (1024.0 * 1024.0),
                         rep->disk_write_bytes_per_sec / (1024.0 * 1024.0),
                         rep->disk_avg_queue_length);
            } else {
                snprintf(r->reason, sizeof(r->reason),
                         "Physical disk throughput averaged about %.1f MB/s "
                         "(%.1f MB/s read, %.1f MB/s write) during the sample. "
                         "This is normal under heavy I/O but worth reviewing if "
                         "unexpected.",
                         thru / (1024.0 * 1024.0),
                         rep->disk_read_bytes_per_sec / (1024.0 * 1024.0),
                         rep->disk_write_bytes_per_sec / (1024.0 * 1024.0));
            }
            wt_str_set(r->action, sizeof(r->action),
                       "Review top disk consumers with 'wintune top --sort disk'.");
            r->severity = WT_SEVERITY_INFO;
            r->risk = WT_RISK_NONE;
            r->confidence_percent = (rep->scan_sample_count > 1) ? 80 : 70;
            wt_confidence_basis(rep, WT_CONF_DISK, r->confidence_percent,
                                r->confidence_basis, sizeof(r->confidence_basis));
        }
    }

    if (rep->disk_ok) {
        /* Flag the most-constrained volume below the threshold. */
        const WT_DiskVolumeMetrics *worst = NULL;
        for (size_t i = 0; i < rep->volume_count; ++i) {
            const WT_DiskVolumeMetrics *v = &rep->volumes[i];
            if (v->free_percent < WT_DISK_FREE_MED_PCT &&
                (worst == NULL || v->free_percent < worst->free_percent)) {
                worst = v;
            }
        }
        if (worst != NULL) {
            WT_Recommendation *r = wt_rec_add(out);
            if (r != NULL) {
                wt_str_set(r->id, sizeof(r->id), "WT-DISK-002");
                wt_str_set(r->title, sizeof(r->title), "A volume is low on free space");
                snprintf(r->reason, sizeof(r->reason),
                         "Drive %c: has only %.1f%% free space "
                         "(%llu of %llu bytes free). Very low free space can "
                         "slow down Windows and prevent updates.",
                         (char)worst->root_path[0], worst->free_percent,
                         (unsigned long long)worst->free_bytes,
                         (unsigned long long)worst->total_bytes);
                wt_str_set(r->action, sizeof(r->action),
                           "Free up space or move files to another volume.");
                r->severity = (worst->free_percent < WT_DISK_FREE_HIGH_PCT)
                                  ? WT_SEVERITY_HIGH : WT_SEVERITY_MEDIUM;
                r->risk = WT_RISK_NONE;
                r->confidence_percent = 95;
                wt_str_set(r->confidence_basis, sizeof(r->confidence_basis),
                           "GetDiskFreeSpaceExW free/total");
            }
        }
    }
}

static void wt_check_storage_health(WT_RecommendationList *out)
{
    WT_StorageHealthReport health;
    WT_Result r = wt_collect_storage_health(&health);
    size_t i;

    if (r != WT_OK && health.disk_count == 0) {
        return;
    }
    if (!health.any_degraded) {
        return;
    }

    for (i = 0; i < health.disk_count; ++i) {
        const WT_StorageDiskHealth *d = &health.disks[i];
        WT_Recommendation *rec;
        if (d->status != WT_STORAGE_HEALTH_DEGRADED) {
            continue;
        }
        rec = wt_rec_add(out);
        if (rec == NULL) {
            break;
        }
        wt_str_set(rec->id, sizeof(rec->id), "WT-DISK-005");
        wt_str_set(rec->title, sizeof(rec->title),
                   "Storage failure prediction reported");
        {
            char model_utf8[128];
            model_utf8[0] = '\0';
            if (d->model[0] != L'\0') {
                (void)WideCharToMultiByte(CP_UTF8, 0, d->model, -1, model_utf8,
                                          (int)sizeof(model_utf8), NULL, NULL);
            }
            if (model_utf8[0] != '\0' && d->temperature_ok) {
                snprintf(rec->reason, sizeof(rec->reason),
                         "PhysicalDrive%u (%s) reported predict_failure=1 "
                         "via Windows storage health at %d C. Continuing to "
                         "use a failing disk risks data loss.",
                         d->physical_drive, model_utf8, d->temperature_c);
            } else if (model_utf8[0] != '\0') {
                snprintf(rec->reason, sizeof(rec->reason),
                         "PhysicalDrive%u (%s) reported predict_failure=1 "
                         "via Windows storage health. Continuing to use a "
                         "failing disk risks data loss.",
                         d->physical_drive, model_utf8);
            } else if (d->temperature_ok) {
                snprintf(rec->reason, sizeof(rec->reason),
                         "PhysicalDrive%u reported predict_failure=1 via "
                         "Windows storage health at %d C. Continuing to use "
                         "a failing disk risks data loss.",
                         d->physical_drive, d->temperature_c);
            } else {
                snprintf(rec->reason, sizeof(rec->reason),
                         "PhysicalDrive%u reported predict_failure=1 via "
                         "Windows storage health. Continuing to use a failing "
                         "disk risks data loss.",
                         d->physical_drive);
            }
        }
        wt_str_set(rec->action, sizeof(rec->action),
                   "Back up important data now. Run your disk vendor's "
                   "diagnostic tool. WinTune does not wipe, format, or repair "
                   "disks.");
        rec->severity = WT_SEVERITY_HIGH;
        rec->risk = WT_RISK_NONE;
        rec->requires_admin = 0;
        rec->rollback_available = 0;
        rec->confidence_percent = 90;
        wt_str_set(rec->confidence_basis, sizeof(rec->confidence_basis),
                   "IOCTL_STORAGE_PREDICT_FAILURE");
        /* One advisory is enough even if multiple disks fail. */
        return;
    }

    for (i = 0; i < health.disk_count; ++i) {
        const WT_StorageDiskHealth *d = &health.disks[i];
        WT_Recommendation *rec;
        if (d->status != WT_STORAGE_HEALTH_WARNING) {
            continue;
        }
        rec = wt_rec_add(out);
        if (rec == NULL) {
            break;
        }
        wt_str_set(rec->id, sizeof(rec->id), "WT-DISK-006");
        wt_str_set(rec->title, sizeof(rec->title),
                   "Storage sensor is outside its threshold");
        {
            char model_utf8[128];
            model_utf8[0] = '\0';
            if (d->model[0] != L'\0') {
                (void)WideCharToMultiByte(CP_UTF8, 0, d->model, -1, model_utf8,
                                          (int)sizeof(model_utf8), NULL, NULL);
            }
            {
                char metrics[192];
                int pos = 0;
                metrics[0] = '\0';
                if (d->temperature_ok) {
                    pos = snprintf(metrics, sizeof(metrics), "%d C",
                                   d->temperature_c);
                }
                if (d->spare_percent >= 0 && pos >= 0 &&
                    (size_t)pos < sizeof(metrics)) {
                    pos += snprintf(metrics + pos, sizeof(metrics) - (size_t)pos,
                                    "%sspare %d%%", pos > 0 ? ", " : "",
                                    d->spare_percent);
                    if (d->spare_threshold_percent >= 0 && pos >= 0 &&
                        (size_t)pos < sizeof(metrics)) {
                        pos += snprintf(metrics + pos,
                                        sizeof(metrics) - (size_t)pos,
                                        " (threshold %d%%)",
                                        d->spare_threshold_percent);
                    }
                }
                if (d->percentage_used >= 0 && pos >= 0 &&
                    (size_t)pos < sizeof(metrics)) {
                    pos += snprintf(metrics + pos, sizeof(metrics) - (size_t)pos,
                                    "%spercentage used %d%%",
                                    pos > 0 ? ", " : "", d->percentage_used);
                }
                if (d->critical_warning > 0 && pos >= 0 &&
                    (size_t)pos < sizeof(metrics)) {
                    pos += snprintf(metrics + pos, sizeof(metrics) - (size_t)pos,
                                    "%scritical_warning 0x%x",
                                    pos > 0 ? ", " : "", d->critical_warning);
                }
                (void)pos;
                if (model_utf8[0] != '\0' && metrics[0] != '\0') {
                    snprintf(rec->reason, sizeof(rec->reason),
                             "PhysicalDrive%u (%s) reports %s. This is "
                             "advisory.",
                             d->physical_drive, model_utf8, metrics);
                } else if (metrics[0] != '\0') {
                    snprintf(rec->reason, sizeof(rec->reason),
                             "PhysicalDrive%u reports %s. This is advisory.",
                             d->physical_drive, metrics);
                } else if (model_utf8[0] != '\0') {
                    snprintf(rec->reason, sizeof(rec->reason),
                             "PhysicalDrive%u (%s) NVMe health log is outside "
                             "the reported threshold. This is advisory.",
                             d->physical_drive, model_utf8);
                } else {
                    snprintf(rec->reason, sizeof(rec->reason),
                             "PhysicalDrive%u NVMe health log is outside the "
                             "reported threshold. This is advisory.",
                             d->physical_drive);
                }
            }
        }
        wt_str_set(rec->action, sizeof(rec->action),
                   "Check vendor diagnostics if this persists. WinTune does "
                   "not wipe, format, or repair disks.");
        rec->severity = WT_SEVERITY_MEDIUM;
        rec->risk = WT_RISK_NONE;
        rec->requires_admin = 0;
        rec->rollback_available = 0;
        rec->confidence_percent = 70;
        wt_str_set(rec->confidence_basis, sizeof(rec->confidence_basis),
                   "Storage temperature property or NVMe health log");
        break;
    }
}

static void wt_check_reliability(WT_RecommendationList *out)
{
    WT_ReliabilityReport rel;
    WT_Result r = wt_collect_reliability(&rel);
    unsigned unexpected;
    WT_Recommendation *rec;
    int has_bugcheck = 0;
    int has_kernel_dump = 0;
    size_t i;

    if (r != WT_OK && !rel.events_ok && rel.dump_meta_count == 0) {
        return;
    }

    unexpected = rel.kernel_power_count + rel.unexpected_shutdown_count;
    if (unexpected >= 1u) {
        rec = wt_rec_add(out);
        if (rec != NULL) {
            wt_str_set(rec->id, sizeof(rec->id), "WT-RELIABILITY-001");
            wt_str_set(rec->title, sizeof(rec->title),
                       "Recent unexpected shutdowns detected");
            snprintf(rec->reason, sizeof(rec->reason),
                     "Event Log shows %u unexpected power/shutdown signal(s) "
                     "in the last %d days (Kernel-Power 41 / Event 6008). "
                     "Systems often feel slow until a clean reboot after hard "
                     "power loss.",
                     unexpected, rel.lookback_days);
            wt_str_set(rec->action, sizeof(rec->action),
                       "Reboot cleanly when convenient. Check power/cables if "
                       "this repeats. Run: wintune reliability");
            rec->severity = (unexpected >= 2u) ? WT_SEVERITY_HIGH
                                               : WT_SEVERITY_MEDIUM;
            rec->risk = WT_RISK_NONE;
            rec->confidence_percent = 85;
            wt_str_set(rec->confidence_basis, sizeof(rec->confidence_basis),
                       "System Event Log 41/6008");
        }
    }

    if (rel.app_crash_count + rel.app_hang_count >= 3u) {
        rec = wt_rec_add(out);
        if (rec != NULL) {
            char top[96];
            top[0] = '\0';
            if (rel.crash_app_count > 0) {
                WideCharToMultiByte(CP_UTF8, 0, rel.crash_apps[0].name, -1, top,
                                    (int)sizeof(top), NULL, NULL);
            }
            wt_str_set(rec->id, sizeof(rec->id), "WT-RELIABILITY-002");
            wt_str_set(rec->title, sizeof(rec->title),
                       "Repeated application crashes or hangs");
            if (top[0] != '\0') {
                snprintf(rec->reason, sizeof(rec->reason),
                         "%u app crash/hang event(s) in the last %d days "
                         "(top: %s x%u). Crash recovery can keep CPU and disk "
                         "busy.",
                         rel.app_crash_count + rel.app_hang_count,
                         rel.lookback_days, top, rel.crash_apps[0].count);
            } else {
                snprintf(rec->reason, sizeof(rec->reason),
                         "%u app crash/hang event(s) in the last %d days. "
                         "Crash recovery can keep CPU and disk busy.",
                         rel.app_crash_count + rel.app_hang_count,
                         rel.lookback_days);
            }
            wt_str_set(rec->action, sizeof(rec->action),
                       "Update or close noisy apps. Inspect with: "
                       "wintune reliability. WinTune does not repair apps.");
            rec->severity = WT_SEVERITY_MEDIUM;
            rec->risk = WT_RISK_NONE;
            rec->confidence_percent = 80;
            wt_str_set(rec->confidence_basis, sizeof(rec->confidence_basis),
                       "Application Event Log 1000/1002");
        }
    }

    if (rel.bugcheck_count >= 1u) {
        has_bugcheck = 1;
    }
    for (i = 0; i < rel.dump_meta_count; ++i) {
        if (_wcsicmp(rel.dumps[i].location, L"minidump") == 0 ||
            _wcsicmp(rel.dumps[i].location, L"memory.dmp") == 0) {
            has_kernel_dump = 1;
            break;
        }
    }
    if (has_bugcheck || has_kernel_dump) {
        rec = wt_rec_add(out);
        if (rec != NULL) {
            wt_str_set(rec->id, sizeof(rec->id), "WT-RELIABILITY-003");
            wt_str_set(rec->title, sizeof(rec->title),
                       "Kernel crash / dump metadata present");
            if (has_kernel_dump) {
                snprintf(rec->reason, sizeof(rec->reason),
                         "Found %u bugcheck report(s) and %zu local kernel "
                         "dump file(s) in the last %d days. A recent bugcheck "
                         "can explain lingering slowness.",
                         rel.bugcheck_count, rel.dump_meta_count,
                         rel.lookback_days);
            } else {
                snprintf(rec->reason, sizeof(rec->reason),
                         "Found %u bugcheck report(s) in the last %d days. "
                         "A recent bugcheck can explain lingering slowness.",
                         rel.bugcheck_count, rel.lookback_days);
            }
            wt_str_set(rec->action, sizeof(rec->action),
                       "Review dumps with WinDbg or vendor tools if needed. "
                       "WinTune never opens or uploads dump contents. "
                       "Run: wintune reliability");
            rec->severity = WT_SEVERITY_HIGH;
            rec->risk = WT_RISK_NONE;
            rec->confidence_percent = 88;
            wt_str_set(rec->confidence_basis, sizeof(rec->confidence_basis),
               "System 1001 / local dump metadata");
        }
    }
}

static void wt_check_maintenance(const WT_ScanReport *rep,
                                 WT_RecommendationList *out)
{
    WT_MaintenanceReport maint;
    WT_Recommendation *rec;

    if (wt_maintenance_from_scan(&maint, rep) != WT_OK) {
        return;
    }
    if (!maint.overlap) {
        return;
    }

    if (maint.defender_active && (maint.cpu_hot || maint.disk_hot)) {
        rec = wt_rec_add(out);
        if (rec != NULL) {
            wt_str_set(rec->id, sizeof(rec->id), "WT-MAINT-001");
            wt_str_set(rec->title, sizeof(rec->title),
                       "Defender activity overlaps busy samples");
            if (maint.disk_hot && maint.cpu_hot) {
                snprintf(rec->reason, sizeof(rec->reason),
                         "CPU averaged %.1f%% (%u hot of %u samples) and disk "
                         "active time averaged %.1f%% (%u hot) while Defender-"
                         "related processes or scans were active. Security "
                         "scans are important but can feel like system "
                         "slowness.",
                         maint.cpu_percent, maint.cpu_hot_samples,
                         maint.sample_count, maint.disk_active_percent,
                         maint.disk_hot_samples);
            } else if (maint.disk_hot) {
                snprintf(rec->reason, sizeof(rec->reason),
                         "Disk active time averaged %.1f%% (%u hot of %u "
                         "samples) while Defender-related processes or scans "
                         "were active. Security scans are important but can "
                         "feel like system slowness.",
                         maint.disk_active_percent, maint.disk_hot_samples,
                         maint.sample_count);
            } else {
                snprintf(rec->reason, sizeof(rec->reason),
                         "CPU averaged %.1f%% (%u hot of %u samples) while "
                         "Defender-related processes or scans were active. "
                         "Security scans are important but can feel like "
                         "system slowness.",
                         maint.cpu_percent, maint.cpu_hot_samples,
                         maint.sample_count);
            }
            wt_str_set(rec->action, sizeof(rec->action),
                       "Prefer Windows Security scheduled scan outside work "
                       "hours / Active hours. Do not disable Defender. "
                       "Run: wintune maintenance");
            rec->severity = WT_SEVERITY_MEDIUM;
            rec->risk = WT_RISK_NONE;
            rec->confidence_percent = 82;
            wt_str_set(rec->confidence_basis, sizeof(rec->confidence_basis),
                       "scan hot samples + Defender process/task");
        }
    }

    if (maint.update_active && (maint.cpu_hot || maint.disk_hot)) {
        rec = wt_rec_add(out);
        if (rec != NULL) {
            wt_str_set(rec->id, sizeof(rec->id), "WT-MAINT-002");
            wt_str_set(rec->title, sizeof(rec->title),
                       "Windows Update/servicing overlaps high load");
            if (maint.disk_hot && maint.cpu_hot) {
                snprintf(rec->reason, sizeof(rec->reason),
                         "Update Orchestrator / servicing workers were active "
                         "while CPU averaged %.1f%% (%u hot of %u) and disk "
                         "active time averaged %.1f%% (%u hot). Installing "
                         "updates during work hours can stall interactive use.",
                         maint.cpu_percent, maint.cpu_hot_samples,
                         maint.sample_count, maint.disk_active_percent,
                         maint.disk_hot_samples);
            } else if (maint.disk_hot) {
                snprintf(rec->reason, sizeof(rec->reason),
                         "Update Orchestrator / servicing workers were active "
                         "while disk active time averaged %.1f%% (%u hot of "
                         "%u samples). Installing updates during work hours "
                         "can stall interactive use.",
                         maint.disk_active_percent, maint.disk_hot_samples,
                         maint.sample_count);
            } else {
                snprintf(rec->reason, sizeof(rec->reason),
                         "Update Orchestrator / servicing workers were active "
                         "while CPU averaged %.1f%% (%u hot of %u samples). "
                         "Installing updates during work hours can stall "
                         "interactive use.",
                         maint.cpu_percent, maint.cpu_hot_samples,
                         maint.sample_count);
            }
            wt_str_set(rec->action, sizeof(rec->action),
                       "Schedule updates/reboots via Windows Update Active "
                       "hours. Do not disable Windows Update. "
                       "Run: wintune maintenance");
            rec->severity = WT_SEVERITY_MEDIUM;
            rec->risk = WT_RISK_NONE;
            rec->confidence_percent = 80;
            wt_str_set(rec->confidence_basis, sizeof(rec->confidence_basis),
                       "scan hot samples + WU/servicing process/task");
        }
    }

    if (maint.optimize_active && maint.disk_hot) {
        rec = wt_rec_add(out);
        if (rec != NULL) {
            wt_str_set(rec->id, sizeof(rec->id), "WT-MAINT-003");
            wt_str_set(rec->title, sizeof(rec->title),
                       "Background optimization overlaps high disk");
            snprintf(rec->reason, sizeof(rec->reason),
                     "Search indexing, defrag/optimize, or compatibility "
                     "assessment overlapped disk active time averaging "
                     "%.1f%% (%u hot of %u samples).",
                     maint.disk_active_percent, maint.disk_hot_samples,
                     maint.sample_count);
            wt_str_set(rec->action, sizeof(rec->action),
                       "Review Task Scheduler / Storage optimize schedule for "
                       "off-peak hours. Do not disable security features. "
                       "Run: wintune maintenance");
            rec->severity = WT_SEVERITY_LOW;
            rec->risk = WT_RISK_NONE;
            rec->confidence_percent = 75;
            wt_str_set(rec->confidence_basis, sizeof(rec->confidence_basis),
                       "disk hot + optimization process/task");
        }
    }

    {
        int classes = (maint.defender_active ? 1 : 0) +
                      (maint.update_active ? 1 : 0) +
                      (maint.optimize_active ? 1 : 0);
        if (classes >= 2) {
            rec = wt_rec_add(out);
            if (rec != NULL) {
                wt_str_set(rec->id, sizeof(rec->id), "WT-MAINT-004");
                wt_str_set(rec->title, sizeof(rec->title),
                           "Multiple maintenance workloads concurrent");
                snprintf(rec->reason, sizeof(rec->reason),
                         "%d maintenance classes were active in the same "
                         "scan window (Defender=%d, Update=%d, "
                         "optimization=%d).",
                         classes, maint.defender_active ? 1 : 0,
                         maint.update_active ? 1 : 0,
                         maint.optimize_active ? 1 : 0);
                wt_str_set(rec->action, sizeof(rec->action),
                           "Stagger Defender scans, updates, and Optimize "
                           "Drives to idle hours when possible. Never disable "
                           "security.");
                rec->severity = WT_SEVERITY_INFO;
                rec->risk = WT_RISK_NONE;
                rec->confidence_percent = 70;
                wt_str_set(rec->confidence_basis, sizeof(rec->confidence_basis),
                           "multiple maint kinds in one window");
            }
        }
    }
}

static void wt_check_cpu(const WT_ScanReport *rep, WT_RecommendationList *out)
{
    int conf;
    int sustained;

    if (!rep->cpu_ok || !rep->cpu.available ||
        rep->cpu.total_usage_percent < WT_CPU_BUSY_PCT) {
        return;
    }

    /* Prefer sustained hot CPU across samples when available. */
    sustained = 1;
    if (rep->cpu_ok_samples > 1u) {
        sustained = ((rep->cpu_hot_samples * 2u) > rep->cpu_ok_samples) ||
                    (rep->cpu.total_usage_percent >= WT_CPU_BUSY_PCT);
    }

    if (!sustained) {
        return;
    }

    conf = wt_confidence_compute(rep, WT_CONF_CPU, 75);
    if (!wt_confidence_should_emit(rep, WT_CONF_CPU, conf)) {
        return;
    }

    WT_Recommendation *r = wt_rec_add(out);
    if (r == NULL) {
        return;
    }
    wt_str_set(r->id, sizeof(r->id), "WT-CPU-001");
    wt_str_set(r->title, sizeof(r->title), "CPU usage is high");
    if (rep->cpu_ok_samples > 1u) {
        snprintf(r->reason, sizeof(r->reason),
                 "Total CPU usage averaged %.1f%% (peak %.1f%%; %u of %u "
                 "samples above %.0f%%). This is normal under active workloads "
                 "but worth reviewing if unexpected.",
                 rep->cpu.total_usage_percent,
                 rep->cpu_max_percent >= 0.0 ? rep->cpu_max_percent
                                             : rep->cpu.total_usage_percent,
                 rep->cpu_hot_samples, rep->cpu_ok_samples, WT_CPU_BUSY_PCT);
    } else {
        snprintf(r->reason, sizeof(r->reason),
                 "Total CPU usage was %.1f%% during the sample. This is normal "
                 "under active workloads but worth reviewing if unexpected.",
                 rep->cpu.total_usage_percent);
    }
    wt_str_set(r->action, sizeof(r->action),
               "Review top CPU consumers with 'wintune top'.");
    r->severity = WT_SEVERITY_INFO;
    r->risk = WT_RISK_NONE;
    wt_rec_set_confidence(r, rep, WT_CONF_CPU, 75);
}

static void wt_check_boot(const WT_ScanReport *rep, WT_RecommendationList *out)
{
    if (!rep->boot_ok) {
        return;
    }

    const WT_BootReport *b = &rep->boot;
    const WT_BootHistory *h = &b->history;
    int sustained_slow = 0;
    int conf = 70;

    /* Phase 32/138: avoid single-boot noise; confidence tracks history.count. */
    if (h->count >= 2 && h->slow_count >= 2) {
        sustained_slow = 1;
        conf = (h->count >= 4) ? 90 : 85;
    } else if (h->count >= 3 && h->avg_duration_ms >= WT_BOOT_SLOW_MS) {
        sustained_slow = 1;
        conf = 82;
    } else if (h->count >= 2 && b->boot_duration_ms >= WT_BOOT_SLOW_MS &&
               h->avg_duration_ms >= WT_BOOT_SLOW_MS) {
        sustained_slow = 1;
        conf = 75;
    }

    if (sustained_slow) {
        int boot_conf = wt_confidence_compute(rep, WT_CONF_BOOT, conf);
        if (wt_confidence_should_emit(rep, WT_CONF_BOOT, boot_conf)) {
            WT_Recommendation *r = wt_rec_add(out);
            if (r != NULL) {
                wt_str_set(r->id, sizeof(r->id), "WT-BOOT-001");
                wt_str_set(r->title, sizeof(r->title),
                           "Recent boots are slower than expected");
                snprintf(r->reason, sizeof(r->reason),
                         "Across %zu recent boots, average duration is %lu ms "
                         "(%.1f s); %u of %zu were above 60 s. Last boot was "
                         "%s (%.1f s). Sustained slow boots often indicate "
                         "startup apps, drivers, or disk contention — not a "
                         "one-off spike.",
                         h->count, h->avg_duration_ms,
                         h->avg_duration_ms / 1000.0, h->slow_count, h->count,
                         wt_boot_kind_name(b->last_boot_kind),
                         b->boot_duration_ms / 1000.0);
                wt_str_set(r->action, sizeof(r->action),
                           "Run 'wintune boot analyze' and review startup apps.");
                r->severity = (h->avg_duration_ms >= 120000u ||
                               b->boot_duration_ms >= 120000u)
                                  ? WT_SEVERITY_MEDIUM
                                  : WT_SEVERITY_LOW;
                r->risk = WT_RISK_NONE;
                r->confidence_percent = boot_conf;
                wt_confidence_basis(rep, WT_CONF_BOOT, r->confidence_percent,
                                    r->confidence_basis,
                                    sizeof(r->confidence_basis));
            }
        }
    }

    if (b->is_degraded) {
        int deg_base = 80;
        int deg_conf;
        if (h->count >= 2 && h->degraded_count >= 2) {
            deg_base = 88;
        } else if (h->count <= 1) {
            deg_base = 60;
        }
        deg_conf = wt_confidence_compute(rep, WT_CONF_BOOT, deg_base);
        if (wt_confidence_should_emit(rep, WT_CONF_BOOT, deg_conf)) {
            WT_Recommendation *r = wt_rec_add(out);
            if (r != NULL) {
                wt_str_set(r->id, sizeof(r->id), "WT-BOOT-002");
                wt_str_set(r->title, sizeof(r->title),
                           "Windows detected boot performance degradation");
                snprintf(r->reason, sizeof(r->reason),
                         "The Diagnostic-Performance log reports boot "
                         "degradation on the last %s boot (%.1f s). Across "
                         "%zu recent boots, %u were degraded.%s%s",
                         wt_boot_kind_name(b->last_boot_kind),
                         b->boot_duration_ms / 1000.0, h->count,
                         h->degraded_count,
                         (h->degraded_count <= 1)
                             ? " Confirm with another reboot before major "
                               "changes."
                             : "",
                         b->degradation_summary[0] != L'\0'
                             ? " See 'wintune boot analyze' for component "
                               "details."
                             : "");
                wt_str_set(r->action, sizeof(r->action), "wintune boot analyze");
                r->severity = WT_SEVERITY_MEDIUM;
                r->risk = WT_RISK_NONE;
                r->confidence_percent = deg_conf;
                wt_confidence_basis(rep, WT_CONF_BOOT, r->confidence_percent,
                                    r->confidence_basis,
                                    sizeof(r->confidence_basis));
            }
        }
    }

    /* Phase 135: calm unsigned-driver finding (never remove/disable). */
    {
        size_t unsigned_n = 0;
        size_t first = (size_t)-1;
        for (size_t i = 0; i < b->component_count; ++i) {
            if (b->components[i].unsigned_driver) {
                if (first == (size_t)-1) {
                    first = i;
                }
                unsigned_n++;
            }
        }
        if (unsigned_n > 0 && first != (size_t)-1) {
            int uconf = wt_confidence_compute(rep, WT_CONF_BOOT, 70);
            if (wt_confidence_should_emit(rep, WT_CONF_BOOT, uconf)) {
                WT_Recommendation *r = wt_rec_add(out);
                if (r != NULL) {
                    const WT_BootComponent *c = &b->components[first];
                    wt_str_set(r->id, sizeof(r->id), "WT-BOOT-003");
                    wt_str_set(r->title, sizeof(r->title),
                               "Unsigned boot driver(s) in the start waterfall");
                    if (unsigned_n == 1) {
                        snprintf(r->reason, sizeof(r->reason),
                                 "Boot component '%ls' matched an unsigned "
                                 "driver image. This is a provenance note only "
                                 "— WinTune does not remove or disable drivers.",
                                 c->name);
                    } else {
                        snprintf(r->reason, sizeof(r->reason),
                                 "%zu unsigned drivers appear in the boot "
                                 "waterfall (first: '%ls'). Review calmly; "
                                 "unsigned alone is not malware and WinTune "
                                 "will not remove them.",
                                 unsigned_n, c->name);
                    }
                    wt_str_set(r->action, sizeof(r->action),
                               "wintune boot analyze (read-only review)");
                    r->severity = WT_SEVERITY_LOW;
                    r->risk = WT_RISK_NONE;
                    r->confidence_percent = uconf;
                    wt_confidence_basis(rep, WT_CONF_BOOT, r->confidence_percent,
                                        r->confidence_basis,
                                        sizeof(r->confidence_basis));
                }
            }
        }
    }

    for (size_t i = 0; i < b->component_count; ++i) {
        const WT_BootComponent *c = &b->components[i];
        WT_StartupEntry *entries = NULL;
        size_t entry_count = 0;
        size_t best = (size_t)-1;
        size_t j;
        WT_Recommendation *r;

        if (c->duration_ms < WT_BOOT_APP_SLOW_MS) {
            continue;
        }
        if (c->kind != WT_BOOT_COMP_APPLICATION &&
            c->kind != WT_BOOT_COMP_DEGRADATION) {
            continue;
        }

        r = wt_rec_add(out);
        if (r == NULL) {
            break;
        }
        wt_str_set(r->id, sizeof(r->id), "WT-STARTUP-001");
        wt_str_set(r->title, sizeof(r->title),
                   "A startup component had high measured delay");
        r->severity = (c->duration_ms >= 10000u) ? WT_SEVERITY_MEDIUM
                                                 : WT_SEVERITY_LOW;
        r->risk = WT_RISK_LOW;
        r->confidence_percent = 75;
        wt_str_set(r->confidence_basis, sizeof(r->confidence_basis),
                   "Diagnostic-Performance boot component duration");

        /* Phase 84: when the measured component maps to a StartupApproved
         * entry, route apply through that disable path (target id required). */
        entries = (WT_StartupEntry *)malloc(sizeof(WT_StartupEntry) *
                                            WT_MAX_STARTUP_ENTRIES);
        if (entries != NULL &&
            wt_collect_startup_entries(entries, WT_MAX_STARTUP_ENTRIES,
                                       &entry_count) == WT_OK) {
            wt_startup_apply_measured(entries, entry_count, b);
            for (j = 0; j < entry_count; ++j) {
                WT_StartupEntry *e = &entries[j];
                if (!e->enabled || wt_startup_is_systemish(e)) {
                    continue;
                }
                /* RunOnce cannot use StartupApproved delay/disable. */
                if (e->source == WT_STARTUP_SRC_HKCU_RUNONCE ||
                    e->source == WT_STARTUP_SRC_HKLM_RUNONCE) {
                    continue;
                }
                if (!e->measured_available || e->measured_ms != c->duration_ms) {
                    /* Prefer exact measured match; also accept name overlap. */
                    int name_hit = 0;
                    if (e->name[0] != L'\0' && c->name[0] != L'\0') {
                        if (wt_wcs_contains_i(c->name, e->name) ||
                            wt_wcs_contains_i(e->name, c->name)) {
                            name_hit = 1;
                        }
                    }
                    if (!name_hit && e->command[0] != L'\0' &&
                        wt_wcs_contains_i(e->command, c->name)) {
                        name_hit = 1;
                    }
                    if (!name_hit) {
                        continue;
                    }
                }
                if (best == (size_t)-1 ||
                    e->measured_ms > entries[best].measured_ms ||
                    (e->measured_ms == entries[best].measured_ms &&
                     e->impact_score > entries[best].impact_score)) {
                    best = j;
                }
            }
        }

        if (best != (size_t)-1) {
            const WT_StartupEntry *e = &entries[best];
            wt_rec_attach_file_identity(r, &e->identity);
            snprintf(r->reason, sizeof(r->reason),
                     "Windows measured startup component '%ls' adding about "
                     "%lu ms during the last boot/login%s. It correlates with "
                     "startup entry '%ls' (%s). Disabling that entry via "
                     "StartupApproved is reversible with WinTune rollback.",
                     c->name, c->duration_ms,
                     c->is_disk_heavy ? " (disk-heavy)" : "", e->name,
                     wt_startup_source_name(e->source));
            snprintf(r->action, sizeof(r->action),
                     "wintune apply WT-STARTUP-001 \"%ls\"", e->id);
            r->requires_admin = (wcsstr(e->id, L"HKLM") != NULL) ? 1 : 0;
            r->rollback_available = 1;
        } else {
            snprintf(r->reason, sizeof(r->reason),
                     "Windows measured a startup component adding about %lu ms "
                     "during the last boot/login. %s Review with "
                     "'wintune boot analyze' and 'wintune startup --measured', "
                     "then apply with an explicit startup id "
                     "(wintune apply WT-STARTUP-001 <id>).",
                     c->duration_ms,
                     c->is_disk_heavy
                         ? "Disk I/O during startup was reported."
                         : "");
            wt_str_set(r->action, sizeof(r->action),
                       "wintune startup --measured");
            r->requires_admin = 0;
            r->rollback_available = 0;
        }
        free(entries);
        break; /* one startup recommendation per scan to avoid noise */
    }
}

static void wt_check_updates(const WT_ScanReport *rep, WT_RecommendationList *out)
{
    if (!rep->updates_ok) {
        return;
    }

    const WT_UpdateStatus *u = &rep->updates;

    if (u->reboot_required) {
        WT_Recommendation *r = wt_rec_add(out);
        if (r == NULL) {
            return;
        }
        wt_str_set(r->id, sizeof(r->id), "WT-UPDATE-001");
        wt_str_set(r->title, sizeof(r->title),
                   "A reboot is pending to finish updates or servicing");
        {
            int signals = (u->reboot_wu ? 1 : 0) + (u->reboot_cbs ? 1 : 0) +
                          (u->reboot_pending_file_rename ? 1 : 0);
            char kinds[96];
            int kpos = 0;
            kinds[0] = '\0';
            if (u->reboot_wu) {
                kpos = snprintf(kinds, sizeof(kinds), "Windows Update");
            }
            if (u->reboot_cbs && kpos >= 0 && (size_t)kpos < sizeof(kinds)) {
                kpos += snprintf(kinds + kpos, sizeof(kinds) - (size_t)kpos,
                                 "%scomponent servicing",
                                 kpos > 0 ? ", " : "");
            }
            if (u->reboot_pending_file_rename && kpos >= 0 &&
                (size_t)kpos < sizeof(kinds)) {
                kpos += snprintf(kinds + kpos, sizeof(kinds) - (size_t)kpos,
                                 "%sfile operations", kpos > 0 ? ", " : "");
            }
            (void)kpos;
            if (kinds[0] != '\0') {
                snprintf(r->reason, sizeof(r->reason),
                         "Windows reports a pending reboot (%d signal(s): %s). "
                         "Leaving the machine without rebooting can leave "
                         "updates incomplete and may keep showing restart "
                         "prompts.",
                         signals > 0 ? signals : 1, kinds);
            } else {
                snprintf(r->reason, sizeof(r->reason),
                         "Windows reports a pending reboot (reboot_required=1). "
                         "Leaving the machine without rebooting can leave "
                         "updates incomplete and may keep showing restart "
                         "prompts.");
            }
        }
        wt_str_set(r->action, sizeof(r->action),
                   "Schedule a reboot when convenient; run 'wintune updates'.");
        r->severity = WT_SEVERITY_MEDIUM;
        r->risk = WT_RISK_LOW;
        r->requires_admin = 0;
        r->rollback_available = 0;
        r->confidence_percent = 95;
        wt_str_set(r->confidence_basis, sizeof(r->confidence_basis),
                   "Windows Update / CBS reboot-required flags");
    }

    if (u->search_available && u->pending_mandatory_count > 0) {
        WT_Recommendation *r = wt_rec_add(out);
        if (r == NULL) {
            return;
        }
        wt_str_set(r->id, sizeof(r->id), "WT-UPDATE-002");
        wt_str_set(r->title, sizeof(r->title),
                   "Mandatory Windows updates are pending");
        snprintf(r->reason, sizeof(r->reason),
                 "Windows Update reports %lu mandatory update(s) not yet "
                 "installed. WinTune does not install updates; review them in "
                 "Settings > Windows Update.",
                 u->pending_mandatory_count);
        wt_str_set(r->action, sizeof(r->action), "wintune updates");
        r->severity = WT_SEVERITY_MEDIUM;
        r->risk = WT_RISK_NONE;
        r->requires_admin = 0;
        r->rollback_available = 0;
        r->confidence_percent = 90;
        wt_str_set(r->confidence_basis, sizeof(r->confidence_basis),
                   "IUpdateSearcher pending mandatory count");
    } else if (u->search_available && u->pending_count >= 5) {
        WT_Recommendation *r = wt_rec_add(out);
        if (r == NULL) {
            return;
        }
        wt_str_set(r->id, sizeof(r->id), "WT-UPDATE-003");
        wt_str_set(r->title, sizeof(r->title),
                   "Many Windows updates are pending");
        snprintf(r->reason, sizeof(r->reason),
                 "Windows Update reports %lu pending update(s). Installing "
                 "them during maintenance can improve security and stability.",
                 u->pending_count);
        wt_str_set(r->action, sizeof(r->action), "wintune updates");
        r->severity = WT_SEVERITY_LOW;
        r->risk = WT_RISK_NONE;
        r->confidence_percent = 85;
        wt_str_set(r->confidence_basis, sizeof(r->confidence_basis),
                   "IUpdateSearcher pending update count");
    }

    if (u->wu_service_running == 0) {
        WT_Recommendation *r = wt_rec_add(out);
        if (r == NULL) {
            return;
        }
        wt_str_set(r->id, sizeof(r->id), "WT-UPDATE-004");
        wt_str_set(r->title, sizeof(r->title),
                   "Windows Update service is not running");
        snprintf(r->reason, sizeof(r->reason),
                 "The Windows Update service (wuauserv) reports "
                 "running=%d (stopped). Updates cannot be checked or "
                 "installed until it is running.",
                 u->wu_service_running);
        wt_str_set(r->action, sizeof(r->action),
                   "Start the Windows Update service or use Settings > Windows Update.");
        r->severity = WT_SEVERITY_LOW;
        r->risk = WT_RISK_NONE;
        r->confidence_percent = 90;
        wt_str_set(r->confidence_basis, sizeof(r->confidence_basis),
                   "Service Control Manager wuauserv state");
    }
}

static void wt_check_blockers(const WT_ScanReport *rep, WT_RecommendationList *out)
{
    WT_BlockerReport *blockers;
    WT_Recommendation *r;

    if (!rep->updates_ok || !rep->updates.reboot_required) {
        return;
    }

    /* ~300 KB — keep off the stack (default 1 MB process stack). */
    blockers = (WT_BlockerReport *)malloc(sizeof(*blockers));
    if (blockers == NULL) {
        return;
    }
    wt_blocker_report_init(blockers);
    if (wt_collect_blockers(blockers) != WT_OK) {
        free(blockers);
        return;
    }
    if (blockers->process_blocker_count == 0 &&
        blockers->locked_file_count == 0) {
        free(blockers);
        return;
    }

    r = wt_rec_add(out);
    if (r == NULL) {
        free(blockers);
        return;
    }
    wt_str_set(r->id, sizeof(r->id), "WT-BLOCKER-001");
    wt_str_set(r->title, sizeof(r->title),
               "Applications or file locks may block restart");
    snprintf(r->reason, sizeof(r->reason),
             "WinTune detected %lu application(s) with shutdown blocks and "
             "%lu locked file path(s). These can prevent Windows Update or "
             "servicing from completing until they are closed.",
             blockers->process_blocker_count, blockers->locked_file_count);
    wt_str_set(r->action, sizeof(r->action), "wintune blockers");
    r->severity = WT_SEVERITY_MEDIUM;
    r->risk = WT_RISK_NONE;
    r->requires_admin = 0;
    r->rollback_available = 0;
    r->confidence_percent = 85;
    wt_str_set(r->confidence_basis, sizeof(r->confidence_basis),
               "Restart Manager shutdown blocks / locked files");
    free(blockers);
}

static int wt_startup_is_systemish(const WT_StartupEntry *e)
{
    if (e == NULL) {
        return 1;
    }
    if (e->identity.origin == WT_ORIGIN_MICROSOFT ||
        e->identity.signature == WT_SIG_SIGNED_MICROSOFT) {
        return 1;
    }
    const wchar_t *cmd = e->command;
    if (cmd[0] == L'\0') {
        return 0;
    }
    if (wcsstr(cmd, L"\\Windows\\") != NULL ||
        wcsstr(cmd, L"\\Microsoft\\") != NULL ||
        wcsstr(cmd, L"Windows Defender") != NULL ||
        wcsstr(cmd, L"SecurityHealth") != NULL) {
        return 1;
    }
    return 0;
}

static int wt_startup_entry_qualifies(const WT_StartupEntry *e)
{
    if (e == NULL || !e->enabled) {
        return 0;
    }
    /* Phase 85: delay uses StartupApproved — RunOnce cannot be delayed. */
    if (e->source == WT_STARTUP_SRC_HKCU_RUNONCE ||
        e->source == WT_STARTUP_SRC_HKLM_RUNONCE) {
        return 0;
    }
    if (e->impact_score < WT_IMPACT_RECOMMEND_SCORE_MIN ||
        e->impact_confidence < WT_IMPACT_RECOMMEND_CONF_MIN) {
        return 0;
    }
    if (wt_startup_is_systemish(e)) {
        return 0;
    }
    return 1;
}

/* Prefer Run keys over Startup folders when scores tie (Phase 78). */
static int wt_startup_source_rank(WT_StartupSource source)
{
    switch (source) {
    case WT_STARTUP_SRC_HKCU_RUN:
    case WT_STARTUP_SRC_HKLM_RUN:
        return 0;
    case WT_STARTUP_SRC_HKCU_RUNONCE:
    case WT_STARTUP_SRC_HKLM_RUNONCE:
        return 1;
    case WT_STARTUP_SRC_USER_FOLDER:
    case WT_STARTUP_SRC_COMMON_FOLDER:
        return 2;
    default:
        return 3;
    }
}

static int wt_startup_better_pick(const WT_StartupEntry *cand,
                                  const WT_StartupEntry *best)
{
    if (best == NULL) {
        return 1;
    }
    if (cand->impact_score != best->impact_score) {
        return cand->impact_score > best->impact_score;
    }
    if (cand->impact_confidence != best->impact_confidence) {
        return cand->impact_confidence > best->impact_confidence;
    }
    return wt_startup_source_rank(cand->source) <
           wt_startup_source_rank(best->source);
}

/* Phase 78: one finding per binary across Run / folder / task. */
static void wt_check_startup_actions(const WT_ScanReport *report,
                                     WT_RecommendationList *out,
                                     wchar_t *suppress_image, size_t suppress_cap)
{
    WT_StartupEntry *entries;
    size_t count = 0;
    size_t best = (size_t)-1;
    size_t i;
    unsigned int extra_locations = 0;

    if (suppress_image != NULL && suppress_cap > 0) {
        suppress_image[0] = L'\0';
    }
    /* ~686 KB — heap to avoid default 1 MB stack overflow with scan report. */
    entries = (WT_StartupEntry *)malloc(sizeof(WT_StartupEntry) *
                                        WT_MAX_STARTUP_ENTRIES);
    if (entries == NULL) {
        return;
    }
    if (wt_collect_startup_entries(entries, WT_MAX_STARTUP_ENTRIES, &count) !=
        WT_OK) {
        free(entries);
        return;
    }
    if (report != NULL && report->boot_ok) {
        wt_startup_apply_measured(entries, count, &report->boot);
    }

    for (i = 0; i < count; ++i) {
        WT_StartupEntry *e = &entries[i];
        WT_ImpactInput in;
        WT_ImpactScore score;
        wt_impact_input_from_startup(e, &in);
        if (report != NULL && report->processes_ok) {
            wt_impact_attach_runtime(&in, report->top_processes,
                                     report->top_process_count);
        }
        wt_impact_score_compute(&in, &score);
        wt_impact_apply_to_startup(e, &score);
    }

    for (i = 0; i < count; ++i) {
        const WT_StartupEntry *e = &entries[i];
        if (!wt_startup_entry_qualifies(e)) {
            continue;
        }
        if (best != (size_t)-1) {
            const WT_StartupEntry *b = &entries[best];
            if (wt_identity_same_image(e->command, b->command)) {
                /* Same binary in Run and folder: keep one pick. */
                if (wt_startup_better_pick(e, b)) {
                    best = i;
                }
                continue;
            }
        }
        if (best == (size_t)-1 ||
            wt_startup_better_pick(e, &entries[best])) {
            best = i;
        }
    }

    if (best == (size_t)-1) {
        free(entries);
        return;
    }

    {
        const WT_StartupEntry *e = &entries[best];
        WT_Recommendation *r;
        char pub_clause[160];

        for (i = 0; i < count; ++i) {
            if (i == best || !entries[i].enabled) {
                continue;
            }
            if (wt_identity_same_image(entries[i].command, e->command)) {
                extra_locations++;
            }
        }

        r = wt_rec_add(out);
        if (r == NULL) {
            free(entries);
            return;
        }
        wt_str_set(r->id, sizeof(r->id), "WT-STARTUP-002");
        wt_str_set(r->title, sizeof(r->title),
                   "Consider delaying a high-impact startup entry");
        wt_rec_attach_file_identity(r, &e->identity);
        wt_rec_format_publisher_clause(&e->identity, pub_clause,
                                       sizeof(pub_clause));
        if (e->measured_available) {
            if (extra_locations > 0) {
                snprintf(r->reason, sizeof(r->reason),
                         "Startup entry '%ls' (%s) scored %d/100 impact "
                         "(confidence %d%%) with about %lu ms measured login "
                         "delay. %s. Same binary also appears in %u other Run/"
                         "Startup location(s); only one finding is reported. "
                         "Delaying it by 30 seconds can spread login work "
                         "without removing the entry; undo via WinTune "
                         "rollback.",
                         e->name, wt_startup_source_name(e->source),
                         e->impact_score, e->impact_confidence, e->measured_ms,
                         pub_clause, extra_locations);
            } else {
                snprintf(r->reason, sizeof(r->reason),
                         "Startup entry '%ls' (%s) scored %d/100 impact "
                         "(confidence %d%%) with about %lu ms measured login "
                         "delay. %s. Delaying it by 30 seconds can spread "
                         "login work without removing the entry; undo via "
                         "WinTune rollback.",
                         e->name, wt_startup_source_name(e->source),
                         e->impact_score, e->impact_confidence, e->measured_ms,
                         pub_clause);
            }
        } else if (extra_locations > 0) {
            snprintf(r->reason, sizeof(r->reason),
                     "Startup entry '%ls' (%s) scored %d/100 impact "
                     "(confidence %d%%). %s. Same binary also appears in %u "
                     "other Run/Startup location(s); only one finding is "
                     "reported. Delaying it by 30 seconds can spread login "
                     "work without removing the entry; undo via WinTune "
                     "rollback.",
                     e->name, wt_startup_source_name(e->source),
                     e->impact_score, e->impact_confidence, pub_clause,
                     extra_locations);
        } else {
            snprintf(r->reason, sizeof(r->reason),
                     "Startup entry '%ls' (%s) scored %d/100 impact "
                     "(confidence %d%%) from publisher/heuristic/runtime "
                     "evidence. %s. Delaying it by 30 seconds can spread "
                     "login work without removing the entry; undo via "
                     "WinTune rollback.",
                     e->name, wt_startup_source_name(e->source),
                     e->impact_score, e->impact_confidence, pub_clause);
        }
        snprintf(r->action, sizeof(r->action),
                 "wintune apply WT-STARTUP-002 \"%ls\" --seconds 30", e->id);
        r->severity = WT_SEVERITY_MEDIUM;
        r->risk = WT_RISK_LOW;
        r->requires_admin = (wcsstr(e->id, L"HKLM") != NULL) ? 1 : 0;
        r->rollback_available = 1;
        r->confidence_percent = e->impact_confidence;
        wt_rec_set_impact_basis(r, report, e->measured_available);
        if (suppress_image != NULL && suppress_cap > 0) {
            (void)wt_identity_image_key(e->command, suppress_image, suppress_cap);
        }
    }
    free(entries);
}

static void wt_check_task_actions(const WT_ScanReport *report,
                                  WT_RecommendationList *out,
                                  const wchar_t *suppress_image)
{
    WT_ScheduledTask *tasks;
    size_t count = 0;

    /* ~677 KB — heap to avoid stacking with scan + startup buffers. */
    tasks = (WT_ScheduledTask *)malloc(sizeof(WT_ScheduledTask) *
                                       WT_MAX_SCHEDULED_TASKS);
    if (tasks == NULL) {
        return;
    }
    if (wt_collect_scheduled_tasks(tasks, WT_MAX_SCHEDULED_TASKS, &count,
                                   WT_TASK_FILTER_LOGON) != WT_OK) {
        free(tasks);
        return;
    }
    if (report != NULL && report->boot_ok) {
        wt_tasks_apply_measured(tasks, count, &report->boot);
    }

    for (size_t i = 0; i < count; ++i) {
        WT_ScheduledTask *t = &tasks[i];
        WT_ImpactInput in;
        WT_ImpactScore score;
        wt_impact_input_from_task(t, &in);
        if (report != NULL && report->processes_ok) {
            wt_impact_attach_runtime(&in, report->top_processes,
                                     report->top_process_count);
        }
        wt_impact_score_compute(&in, &score);
        wt_impact_apply_to_task(t, &score);
    }

    for (size_t i = 0; i < count; ++i) {
        const WT_ScheduledTask *t = &tasks[i];
        wchar_t task_key[MAX_PATH];

        if (!t->enabled) {
            continue;
        }
        if (wt_task_is_protected(t)) {
            continue;
        }
        if (t->impact_score < WT_IMPACT_RECOMMEND_SCORE_MIN ||
            t->impact_confidence < WT_IMPACT_RECOMMEND_CONF_MIN) {
            continue;
        }
        if (t->delay_seconds > 0) {
            continue;
        }
        /* Phase 78: skip logon task when the same binary already has a
         * Run/Startup-folder finding. */
        if (suppress_image != NULL && suppress_image[0] != L'\0' &&
            wt_identity_image_key(t->command, task_key, MAX_PATH) &&
            _wcsicmp(task_key, suppress_image) == 0) {
            continue;
        }

        WT_Recommendation *r = wt_rec_add(out);
        WT_FileIdentity id;
        char pub_clause[160];

        if (r == NULL) {
            break;
        }
        ZeroMemory(&id, sizeof(id));
        if (wt_identity_from_command(t->command, &id) != WT_OK) {
            id.signature = WT_SIG_UNAVAILABLE;
            id.origin = WT_ORIGIN_UNKNOWN;
        }
        wt_str_set(r->id, sizeof(r->id), "WT-TASK-001");
        wt_str_set(r->title, sizeof(r->title),
                   "Consider delaying a logon scheduled task");
        wt_rec_attach_file_identity(r, &id);
        wt_rec_format_publisher_clause(&id, pub_clause, sizeof(pub_clause));
        if (t->measured_available) {
            snprintf(r->reason, sizeof(r->reason),
                     "Logon task '%ls' scored %d/100 impact (confidence %d%%) "
                     "with about %lu ms measured login delay. %s. Delaying it "
                     "by 30 seconds can spread login work without removing "
                     "the task.",
                     t->name, t->impact_score, t->impact_confidence,
                     t->measured_ms, pub_clause);
        } else {
            snprintf(r->reason, sizeof(r->reason),
                     "Logon task '%ls' scored %d/100 impact (confidence %d%%). "
                     "%s. Delaying it by 30 seconds can spread login work "
                     "without removing the task.",
                     t->name, t->impact_score, t->impact_confidence,
                     pub_clause);
        }
        snprintf(r->action, sizeof(r->action),
                 "wintune apply WT-TASK-DELAY \"%ls\" --seconds 30", t->id);
        r->severity = WT_SEVERITY_LOW;
        r->risk = WT_RISK_LOW;
        r->requires_admin = 0;
        r->rollback_available = 1;
        r->confidence_percent = t->impact_confidence;
        wt_rec_set_impact_basis(r, report, t->measured_available);
        break;
    }
    free(tasks);
}

static void wt_check_uninstall(const WT_ScanReport *report,
                               WT_RecommendationList *out)
{
    (void)report;
    WT_UninstallAdvice *advice =
        (WT_UninstallAdvice *)malloc(sizeof(WT_UninstallAdvice));
    if (advice == NULL) {
        return;
    }
    if (wt_collect_uninstall_advice(advice, 1, 0) != WT_OK) {
        free(advice);
        return;
    }
    if (advice->candidate_count == 0) {
        free(advice);
        return;
    }

    WT_Recommendation *r = wt_rec_add(out);
    if (r == NULL) {
        free(advice);
        return;
    }
    wt_str_set(r->id, sizeof(r->id), "WT-UNINSTALL-001");
    wt_str_set(r->title, sizeof(r->title),
               "Review installed apps that may be safe to remove");
    snprintf(r->reason, sizeof(r->reason),
             "%zu installed-app candidate(s) match high-impact startup entries. "
             "WinTune never uninstalls software.",
             advice->candidate_count);
    wt_str_set(r->action, sizeof(r->action),
               "wintune apps   (then Settings / winget - you uninstall)");
    r->severity = WT_SEVERITY_LOW;
    r->risk = WT_RISK_NONE;
    r->requires_admin = 0;
    r->rollback_available = 0;
    r->confidence_percent = 70;
    wt_str_set(r->confidence_basis, sizeof(r->confidence_basis),
               "ARP metadata + startup correlation");
    free(advice);
}

static void wt_check_gpu(const WT_ScanReport *rep, WT_RecommendationList *out)
{
    int conf;
    if (!rep->gpu_ok || !rep->gpu.utilization_ok ||
        rep->gpu.max_utilization_percent < 90.0) {
        return;
    }
    conf = wt_confidence_compute(rep, WT_CONF_GPU, 70);
    if (!wt_confidence_should_emit(rep, WT_CONF_GPU, conf)) {
        return;
    }
    WT_Recommendation *r = wt_rec_add(out);
    if (r == NULL) {
        return;
    }
    const WT_GpuAdapter *hot = NULL;
    for (size_t i = 0; i < rep->gpu.adapter_count; ++i) {
        const WT_GpuAdapter *a = &rep->gpu.adapters[i];
        if (!a->utilization_ok) {
            continue;
        }
        if (hot == NULL ||
            a->utilization_percent > hot->utilization_percent) {
            hot = a;
        }
    }
    wt_str_set(r->id, sizeof(r->id), "WT-GPU-001");
    wt_str_set(r->title, sizeof(r->title), "GPU engines are very busy");
    if (hot != NULL) {
        char name_utf8[160];
        WideCharToMultiByte(CP_UTF8, 0, hot->name, -1, name_utf8,
                            sizeof(name_utf8), NULL, NULL);
        snprintf(r->reason, sizeof(r->reason),
                 "GPU engine utilization peaked around %.0f%% on \"%s\" during "
                 "the sample. High GPU load can make the desktop feel laggy "
                 "(compositing, browsers, games, video encode). This is "
                 "informational — WinTune does not change GPU drivers or clocks.",
                 hot->utilization_percent, name_utf8);
    } else {
        snprintf(r->reason, sizeof(r->reason),
                 "GPU engine utilization peaked around %.0f%% during the sample. "
                 "High GPU load can make the desktop feel laggy.",
                 rep->gpu.max_utilization_percent);
    }
    wt_str_set(r->action, sizeof(r->action),
               "Review GPU-heavy apps; wait for encodes/games to finish.");
    r->severity = WT_SEVERITY_INFO;
    r->risk = WT_RISK_NONE;
    wt_rec_set_confidence(r, rep, WT_CONF_GPU, 70);
}

static void wt_check_audio(const WT_ScanReport *rep, WT_RecommendationList *out)
{
    const WT_AudioEndpoint *hit = NULL;
    char name_utf8[160];
    WT_Recommendation *r;

    if (!rep->audio_ok || !rep->audio.available || !rep->audio.any_exclusive) {
        return;
    }
    for (unsigned int i = 0; i < rep->audio.endpoint_count; ++i) {
        if (rep->audio.endpoints[i].probed &&
            rep->audio.endpoints[i].exclusive) {
            hit = &rep->audio.endpoints[i];
            break;
        }
    }
    if (hit == NULL) {
        return;
    }
    r = wt_rec_add(out);
    if (r == NULL) {
        return;
    }
    name_utf8[0] = '\0';
    if (hit->name[0] != L'\0') {
        WideCharToMultiByte(CP_UTF8, 0, hit->name, -1, name_utf8,
                            sizeof(name_utf8), NULL, NULL);
    }
    wt_str_set(r->id, sizeof(r->id), "WT-AUDIO-001");
    wt_str_set(r->title, sizeof(r->title),
               "An audio endpoint is in exclusive mode");
    {
        unsigned int exclusive_count = 0;
        unsigned int i;
        for (i = 0; i < rep->audio.endpoint_count; ++i) {
            if (rep->audio.endpoints[i].probed &&
                rep->audio.endpoints[i].exclusive) {
                exclusive_count++;
            }
        }
        snprintf(r->reason, sizeof(r->reason),
                 "\"%s\" (%s) %s (exclusive=%d, exclusive_only=%d). %u of %u "
                 "probed endpoint(s) are exclusive. Exclusive mode bypasses "
                 "the shared audio engine and can add latency or silence "
                 "other apps. This is a hint only. WinTune does not change "
                 "audio devices or exclusive-mode settings.",
                 name_utf8[0] != '\0' ? name_utf8 : "Audio endpoint",
                 hit->render ? "render" : "capture",
                 hit->exclusive_only ? "is exclusive-only"
                                     : "is currently held in exclusive mode",
                 hit->exclusive ? 1 : 0, hit->exclusive_only ? 1 : 0,
                 exclusive_count, rep->audio.endpoint_count);
    }
    wt_str_set(r->action, sizeof(r->action),
               "Close the app that took exclusive control, or clear exclusive "
               "mode in the device properties.");
    r->severity = WT_SEVERITY_INFO;
    r->risk = WT_RISK_NONE;
    wt_rec_set_confidence(r, rep, WT_CONF_SNAPSHOT, 70);
}

static void wt_check_search(const WT_ScanReport *rep, WT_RecommendationList *out)
{
    WT_Recommendation *r;

    if (!rep->search_ok || !wt_search_backlog_notable(&rep->search)) {
        return;
    }
    r = wt_rec_add(out);
    if (r == NULL) {
        return;
    }
    wt_str_set(r->id, sizeof(r->id), "WT-SEARCH-001");
    wt_str_set(r->title, sizeof(r->title), "Search indexer has a backlog");
    if (rep->search.backlog_ok && rep->search.status_ok) {
        snprintf(r->reason, sizeof(r->reason),
                 "Windows Search catalog is %s with %ld item(s) still to index "
                 "(%ld incremental, %ld notifications, %ld high priority). "
                 "A large backlog can use disk and CPU until it finishes. "
                 "WinTune does not disable Search.",
                 wt_search_status_token(rep->search.status),
                 rep->search.backlog_items, rep->search.incremental_count,
                 rep->search.notification_count,
                 rep->search.high_priority_count);
    } else if (rep->search.backlog_ok) {
        snprintf(r->reason, sizeof(r->reason),
                 "Windows Search still has %ld item(s) to index. A large "
                 "backlog can use disk and CPU until it finishes. WinTune "
                 "does not disable Search.",
                 rep->search.backlog_items);
    } else if (rep->search.items_ok) {
        snprintf(r->reason, sizeof(r->reason),
                 "Windows Search catalog is %s with %ld item(s) indexed. A "
                 "full crawl or catalog recovery can use disk and CPU until "
                 "it finishes. WinTune does not disable Search.",
                 wt_search_status_token(rep->search.status),
                 rep->search.items_indexed);
    } else {
        snprintf(r->reason, sizeof(r->reason),
                 "Windows Search catalog status is %s (status code %d). A "
                 "full crawl or catalog recovery can use disk and CPU until "
                 "it finishes. WinTune does not disable Search.",
                 wt_search_status_token(rep->search.status),
                 rep->search.status);
    }
    wt_str_set(r->action, sizeof(r->action),
               "Wait for indexing to finish, or narrow indexed locations in "
               "Windows Search settings. WinTune does not disable Search.");
    r->severity = WT_SEVERITY_INFO;
    r->risk = WT_RISK_NONE;
    wt_rec_set_confidence(r, rep, WT_CONF_SNAPSHOT, 70);
}

WT_Result wt_generate_recommendations(const WT_ScanReport *report,
                                      WT_RecommendationList *out)
{
    if (report == NULL || out == NULL) {
        return WT_ERR_INVALID_ARGUMENT;
    }
    out->count = 0;

    wt_check_power(report, out);
    wt_check_memory(report, out);
    wt_check_memory_commit(report, out);
    wt_check_memory_hard_faults(report, out);
    wt_check_disk(report, out);
    wt_check_storage_health(out);
    wt_check_reliability(out);
    wt_check_maintenance(report, out);
    wt_check_cpu(report, out);
    wt_check_gpu(report, out);
    wt_check_audio(report, out);
    wt_check_search(report, out);
    wt_check_boot(report, out);
    wt_check_updates(report, out);
    wt_check_blockers(report, out);
    {
        wchar_t startup_image[MAX_PATH];
        startup_image[0] = L'\0';
        wt_check_startup_actions(report, out, startup_image, MAX_PATH);
        wt_check_task_actions(report, out, startup_image);
    }
    wt_check_uninstall(report, out);

    /* Phase 92: hide locally snoozed recommendation ids. */
    wt_snooze_filter_recommendations(out);

    return WT_OK;
}
