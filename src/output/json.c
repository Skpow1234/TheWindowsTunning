#include "output/json.h"

#include "cli/cli.h"        /* WT_VERSION_STRING, WT_CliOptions */
#include "platform/time.h"
#include "platform/console.h"
#include "system/power.h"
#include "system/privilege.h"
#include "system/boot.h"
#include "system/file_identity.h"

#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include <windows.h>

static int g_json_compact = 0;
static int g_json_emit_major = 2; /* default schema 2.0 */

void wt_json_set_compact(WT_JsonWriter *w, int compact)
{
    if (w != NULL) {
        w->compact = compact;
    }
}

void wt_json_set_emit_major(int major)
{
    if (major == 1) {
        g_json_emit_major = 1;
    } else {
        g_json_emit_major = 2;
    }
}

int wt_json_emit_major(void)
{
    return g_json_emit_major;
}

const char *wt_json_emit_schema_version(void)
{
    if (g_json_emit_major <= 1) {
        return WT_JSON_SCHEMA_VERSION_V1;
    }
    return WT_JSON_SCHEMA_VERSION;
}

void wt_json_emit_schema_meta(WT_JsonWriter *w, const char *document)
{
    if (w == NULL) {
        return;
    }
    wt_json_key(w, "schema_version");
    wt_json_string(w, wt_json_emit_schema_version());
    if (g_json_emit_major >= 2) {
        wt_json_key(w, "schema_compat_min");
        wt_json_string(w, WT_JSON_SCHEMA_COMPAT_MIN);
        if (document != NULL && document[0] != '\0') {
            wt_json_key(w, "document");
            wt_json_string(w, document);
        }
    }
}

void wt_json_apply_cli_options(const WT_CliOptions *opts)
{
    g_json_compact = 0;
    g_json_emit_major = 2;
    if (opts == NULL) {
        return;
    }
    if (opts->compact_json || opts->ndjson) {
        g_json_compact = 1;
    }
    if (opts->schema_version != NULL) {
        if (wcscmp(opts->schema_version, L"1") == 0 ||
            wcscmp(opts->schema_version, L"1.0") == 0 ||
            wcscmp(opts->schema_version, L"1.0.0") == 0) {
            g_json_emit_major = 1;
        } else if (wcscmp(opts->schema_version, L"2") == 0 ||
                   wcscmp(opts->schema_version, L"2.0") == 0 ||
                   wcscmp(opts->schema_version, L"2.0.0") == 0) {
            g_json_emit_major = 2;
        }
    }
}

/* ------------------------------------------------------------------ */
/* Low-level writer                                                    */
/* ------------------------------------------------------------------ */

void wt_json_init(WT_JsonWriter *w, FILE *out)
{
    w->out = out;
    w->depth = 0;
    w->expect_value = 0;
    w->compact = g_json_compact;
    for (int i = 0; i < WT_JSON_MAX_DEPTH; ++i) {
        w->counts[i] = 0;
    }
}

static void wt_json_newline_indent(WT_JsonWriter *w, int level)
{
    if (w->compact) {
        return;
    }
    fputc('\n', w->out);
    for (int i = 0; i < level * 2; ++i) {
        fputc(' ', w->out);
    }
}

/* Prefix for a value that is an array element or top-level value. After a key,
 * the value follows ": " directly and no prefix is needed. */
static void wt_json_value_prefix(WT_JsonWriter *w)
{
    if (w->expect_value) {
        w->expect_value = 0;
        return;
    }
    if (w->depth > 0) {
        if (w->counts[w->depth - 1] > 0) {
            fputc(',', w->out);
        }
        wt_json_newline_indent(w, w->depth);
        w->counts[w->depth - 1]++;
    }
}

static void wt_json_write_escaped(WT_JsonWriter *w, const char *s)
{
    fputc('"', w->out);
    for (const unsigned char *p = (const unsigned char *)s; *p != '\0'; ++p) {
        unsigned char c = *p;
        switch (c) {
        case '"':  fputs("\\\"", w->out); break;
        case '\\': fputs("\\\\", w->out); break;
        case '\b': fputs("\\b", w->out);  break;
        case '\f': fputs("\\f", w->out);  break;
        case '\n': fputs("\\n", w->out);  break;
        case '\r': fputs("\\r", w->out);  break;
        case '\t': fputs("\\t", w->out);  break;
        default:
            if (c < 0x20) {
                fprintf(w->out, "\\u%04x", c);
            } else {
                fputc((int)c, w->out);
            }
            break;
        }
    }
    fputc('"', w->out);
}

void wt_json_begin_object(WT_JsonWriter *w)
{
    wt_json_value_prefix(w);
    fputc('{', w->out);
    if (w->depth < WT_JSON_MAX_DEPTH) {
        w->depth++;
        w->counts[w->depth - 1] = 0;
    }
}

void wt_json_end_object(WT_JsonWriter *w)
{
    int members = 0;
    if (w->depth > 0) {
        members = w->counts[w->depth - 1];
        w->depth--;
    }
    if (members > 0) {
        wt_json_newline_indent(w, w->depth);
    }
    fputc('}', w->out);
}

void wt_json_begin_array(WT_JsonWriter *w)
{
    wt_json_value_prefix(w);
    fputc('[', w->out);
    if (w->depth < WT_JSON_MAX_DEPTH) {
        w->depth++;
        w->counts[w->depth - 1] = 0;
    }
}

void wt_json_end_array(WT_JsonWriter *w)
{
    int members = 0;
    if (w->depth > 0) {
        members = w->counts[w->depth - 1];
        w->depth--;
    }
    if (members > 0) {
        wt_json_newline_indent(w, w->depth);
    }
    fputc(']', w->out);
}

void wt_json_key(WT_JsonWriter *w, const char *key)
{
    if (w->depth > 0) {
        if (w->counts[w->depth - 1] > 0) {
            fputc(',', w->out);
        }
        if (!w->compact) {
            wt_json_newline_indent(w, w->depth);
        }
        w->counts[w->depth - 1]++;
    }
    wt_json_write_escaped(w, key);
    if (w->compact) {
        fputc(':', w->out);
    } else {
        fputs(": ", w->out);
    }
    w->expect_value = 1;
}

void wt_json_string(WT_JsonWriter *w, const char *utf8)
{
    wt_json_value_prefix(w);
    wt_json_write_escaped(w, utf8 != NULL ? utf8 : "");
}

void wt_json_wstring(WT_JsonWriter *w, const wchar_t *ws)
{
    char stack_buf[1024];
    char *heap_buf = NULL;
    char *utf8 = stack_buf;
    int needed;
    int n;

    if (ws == NULL) {
        ws = L"";
    }
    needed = WideCharToMultiByte(CP_UTF8, 0, ws, -1, NULL, 0, NULL, NULL);
    if (needed <= 0) {
        wt_json_value_prefix(w);
        wt_json_write_escaped(w, "");
        return;
    }
    if (needed > (int)sizeof(stack_buf)) {
        heap_buf = (char *)malloc((size_t)needed);
        if (heap_buf == NULL) {
            /* Fall back to truncated stack convert rather than dropping output. */
            n = WideCharToMultiByte(CP_UTF8, 0, ws, -1, stack_buf,
                                    (int)sizeof(stack_buf), NULL, NULL);
            if (n <= 0) {
                stack_buf[0] = '\0';
            } else {
                stack_buf[sizeof(stack_buf) - 1] = '\0';
            }
            wt_json_value_prefix(w);
            wt_json_write_escaped(w, stack_buf);
            return;
        }
        utf8 = heap_buf;
    }
    n = WideCharToMultiByte(CP_UTF8, 0, ws, -1, utf8, needed, NULL, NULL);
    if (n <= 0) {
        utf8[0] = '\0';
    }
    wt_json_value_prefix(w);
    wt_json_write_escaped(w, utf8);
    free(heap_buf);
}

void wt_json_uint64(WT_JsonWriter *w, unsigned long long value)
{
    wt_json_value_prefix(w);
    fprintf(w->out, "%llu", value);
}

void wt_json_double(WT_JsonWriter *w, double value)
{
    wt_json_value_prefix(w);
    fprintf(w->out, "%.1f", value);
}

void wt_json_bool(WT_JsonWriter *w, int value)
{
    wt_json_value_prefix(w);
    fputs(value ? "true" : "false", w->out);
}

void wt_json_null(WT_JsonWriter *w)
{
    wt_json_value_prefix(w);
    fputs("null", w->out);
}

void wt_json_finish(WT_JsonWriter *w)
{
    fputc('\n', w->out);
}

/* ------------------------------------------------------------------ */
/* High-level emitters                                                 */
/* ------------------------------------------------------------------ */

static void wt_json_emit_identity(WT_JsonWriter *w, const WT_FileIdentity *id)
{
    wt_json_key(w, "publisher");
    if (id != NULL && id->publisher[0] != L'\0') {
        wt_json_wstring(w, id->publisher);
    } else {
        wt_json_null(w);
    }
    wt_json_key(w, "product_name");
    if (id != NULL && id->product_name[0] != L'\0') {
        wt_json_wstring(w, id->product_name);
    } else {
        wt_json_null(w);
    }
    wt_json_key(w, "signature");
    wt_json_string(w, wt_signature_status_name(
                       id != NULL ? id->signature : WT_SIG_UNAVAILABLE));
    wt_json_key(w, "origin");
    wt_json_string(w, wt_publisher_origin_name(
                       id != NULL ? id->origin : WT_ORIGIN_UNKNOWN));
    wt_json_key(w, "location");
    wt_json_string(w, wt_install_location_name(
                       id != NULL ? id->location : WT_LOC_UNKNOWN));
    wt_json_key(w, "unusual_location");
    wt_json_bool(w, id != NULL && id->unusual_location);
    wt_json_key(w, "image_path");
    if (id != NULL && id->path[0] != L'\0') {
        wt_json_wstring(w, id->path);
    } else {
        wt_json_null(w);
    }
}

static void wt_json_emit_process(WT_JsonWriter *w, const WT_ProcessInfo *p)
{
    wt_json_begin_object(w);
    wt_json_key(w, "pid");                wt_json_uint64(w, p->pid);
    wt_json_key(w, "parent_pid");         wt_json_uint64(w, p->parent_pid);
    wt_json_key(w, "session_id");
    if (p->session_ok) {
        wt_json_uint64(w, p->session_id);
    } else {
        wt_json_null(w);
    }
    wt_json_key(w, "integrity");
    wt_json_string(w, wt_integrity_level_name(p->integrity));
    wt_json_key(w, "hung");
    if (p->wait_checked) {
        wt_json_bool(w, p->hung);
    } else {
        wt_json_null(w);
    }
    wt_json_key(w, "wait_cycle");
    if (p->wait_checked) {
        wt_json_bool(w, p->wait_cycle);
    } else {
        wt_json_null(w);
    }
    wt_json_key(w, "name");               wt_json_wstring(w, p->name);
    wt_json_key(w, "working_set_bytes");  wt_json_uint64(w, p->working_set_bytes);
    wt_json_key(w, "private_bytes");      wt_json_uint64(w, p->private_bytes);
    wt_json_key(w, "handle_count");
    if (p->handle_ok) {
        wt_json_uint64(w, p->handle_count);
    } else {
        wt_json_null(w);
    }
    wt_json_key(w, "gdi_count");
    if (p->gdi_ok) {
        wt_json_uint64(w, p->gdi_count);
    } else {
        wt_json_null(w);
    }
    wt_json_key(w, "read_bytes");         wt_json_uint64(w, p->read_bytes);
    wt_json_key(w, "write_bytes");        wt_json_uint64(w, p->write_bytes);
    wt_json_key(w, "cpu_percent");
    if (p->cpu_percent < 0.0) {
        wt_json_null(w);
    } else {
        wt_json_double(w, p->cpu_percent);
    }
    wt_json_key(w, "disk_read_bytes_per_sec");
    if (p->disk_read_bytes_per_sec < 0.0) {
        wt_json_null(w);
    } else {
        wt_json_double(w, p->disk_read_bytes_per_sec);
    }
    wt_json_key(w, "disk_write_bytes_per_sec");
    if (p->disk_write_bytes_per_sec < 0.0) {
        wt_json_null(w);
    } else {
        wt_json_double(w, p->disk_write_bytes_per_sec);
    }
    wt_json_key(w, "net_recv_bytes_per_sec");
    if (p->net_recv_bytes_per_sec < 0.0) {
        wt_json_null(w);
    } else {
        wt_json_double(w, p->net_recv_bytes_per_sec);
    }
    wt_json_key(w, "net_send_bytes_per_sec");
    if (p->net_send_bytes_per_sec < 0.0) {
        wt_json_null(w);
    } else {
        wt_json_double(w, p->net_send_bytes_per_sec);
    }
    wt_json_key(w, "udp_recv_bytes_per_sec");
    if (p->udp_recv_bytes_per_sec < 0.0) {
        wt_json_null(w);
    } else {
        wt_json_double(w, p->udp_recv_bytes_per_sec);
    }
    wt_json_key(w, "udp_send_bytes_per_sec");
    if (p->udp_send_bytes_per_sec < 0.0) {
        wt_json_null(w);
    } else {
        wt_json_double(w, p->udp_send_bytes_per_sec);
    }
    wt_json_emit_identity(w, &p->identity);
    wt_json_end_object(w);
}

static void wt_json_emit_envelope_head(WT_JsonWriter *w, const char *document)
{
    char ts[32];
    if (wt_now_iso8601_utc(ts, sizeof(ts)) != WT_OK) {
        ts[0] = '\0';
    }
    wt_json_emit_schema_meta(w, document);
    wt_json_key(w, "version");       wt_json_string(w, WT_VERSION_STRING);
    wt_json_key(w, "timestamp_utc"); wt_json_string(w, ts);

    wt_json_key(w, "session");
    wt_json_begin_object(w);
    wt_json_key(w, "interactive"); wt_json_bool(w, wt_session_is_interactive());
    wt_json_key(w, "remote");      wt_json_bool(w, wt_session_is_remote());
    wt_json_key(w, "elevated");    wt_json_bool(w, wt_is_process_elevated());
    wt_json_end_object(w);
}

static void wt_json_emit_recommendation(WT_JsonWriter *w,
                                        const WT_Recommendation *r)
{
    wt_json_begin_object(w);
    wt_json_key(w, "id");                 wt_json_string(w, r->id);
    wt_json_key(w, "title");              wt_json_string(w, r->title);
    wt_json_key(w, "severity");           wt_json_string(w, wt_severity_to_string(r->severity));
    wt_json_key(w, "risk");               wt_json_string(w, wt_risk_to_string(r->risk));
    wt_json_key(w, "reason");             wt_json_string(w, r->reason);
    wt_json_key(w, "action");             wt_json_string(w, r->action);
    wt_json_key(w, "requires_admin");     wt_json_bool(w, r->requires_admin);
    wt_json_key(w, "rollback_available"); wt_json_bool(w, r->rollback_available);
    wt_json_key(w, "confidence_percent"); wt_json_uint64(w, (unsigned long long)r->confidence_percent);
    wt_json_key(w, "confidence_basis");
    if (r->confidence_basis[0] != '\0') {
        wt_json_string(w, r->confidence_basis);
    } else {
        wt_json_null(w);
    }
    wt_json_key(w, "publisher");
    if (r->publisher[0] != '\0') {
        wt_json_string(w, r->publisher);
    } else {
        wt_json_null(w);
    }
    wt_json_key(w, "signature");
    if (r->signature[0] != '\0') {
        wt_json_string(w, r->signature);
    } else {
        wt_json_null(w);
    }
    wt_json_end_object(w);
}

static void wt_json_emit_recommendations_array(WT_JsonWriter *w,
                                               const WT_RecommendationList *recs)
{
    wt_json_key(w, "recommendations");
    wt_json_begin_array(w);
    if (recs != NULL) {
        for (size_t i = 0; i < recs->count; ++i) {
            wt_json_emit_recommendation(w, &recs->items[i]);
        }
    }
    wt_json_end_array(w);
}

static void wt_json_emit_boot_object(WT_JsonWriter *w, const WT_BootReport *boot)
{
    wt_json_begin_object(w);
    wt_json_key(w, "available");
    wt_json_bool(w, boot != NULL && boot->boot_duration_ms > 0);
    if (boot == NULL) {
        wt_json_end_object(w);
        return;
    }

    wt_json_key(w, "source"); wt_json_wstring(w, boot->source);
    wt_json_key(w, "boot_duration_ms");
    if (boot->boot_duration_ms > 0) {
        wt_json_uint64(w, boot->boot_duration_ms);
    } else {
        wt_json_null(w);
    }
    wt_json_key(w, "main_path_ms");
    boot->main_path_ms > 0 ? wt_json_uint64(w, boot->main_path_ms) : wt_json_null(w);
    wt_json_key(w, "kernel_init_ms");
    boot->kernel_init_ms > 0 ? wt_json_uint64(w, boot->kernel_init_ms) : wt_json_null(w);
    wt_json_key(w, "driver_init_ms");
    boot->driver_init_ms > 0 ? wt_json_uint64(w, boot->driver_init_ms) : wt_json_null(w);
    wt_json_key(w, "post_boot_ms");
    boot->post_boot_ms > 0 ? wt_json_uint64(w, boot->post_boot_ms) : wt_json_null(w);
    wt_json_key(w, "is_degraded"); wt_json_bool(w, boot->is_degraded);
    wt_json_key(w, "degradation_summary");
    if (boot->degradation_summary[0] != L'\0') {
        wt_json_wstring(w, boot->degradation_summary);
    } else {
        wt_json_null(w);
    }

    wt_json_key(w, "last_boot_kind");
    wt_json_string(w, wt_boot_kind_name(boot->last_boot_kind));

    wt_json_key(w, "history");
    wt_json_begin_object(w);
    wt_json_key(w, "count");
    wt_json_uint64(w, (unsigned long long)boot->history.count);
    wt_json_key(w, "avg_duration_ms");
    wt_json_uint64(w, boot->history.avg_duration_ms);
    wt_json_key(w, "avg_cold_ms");
    wt_json_uint64(w, boot->history.avg_cold_ms);
    wt_json_key(w, "avg_warm_ms");
    wt_json_uint64(w, boot->history.avg_warm_ms);
    wt_json_key(w, "cold_count");
    wt_json_uint64(w, boot->history.cold_count);
    wt_json_key(w, "warm_count");
    wt_json_uint64(w, boot->history.warm_count);
    wt_json_key(w, "unknown_count");
    wt_json_uint64(w, boot->history.unknown_count);
    wt_json_key(w, "slow_count");
    wt_json_uint64(w, boot->history.slow_count);
    wt_json_key(w, "degraded_count");
    wt_json_uint64(w, boot->history.degraded_count);
    wt_json_key(w, "entries");
    wt_json_begin_array(w);
    for (size_t i = 0; i < boot->history.count; ++i) {
        const WT_BootHistoryEntry *e = &boot->history.entries[i];
        wt_json_begin_object(w);
        wt_json_key(w, "kind");
        wt_json_string(w, wt_boot_kind_name(e->kind));
        wt_json_key(w, "boot_duration_ms");
        wt_json_uint64(w, e->boot_duration_ms);
        wt_json_key(w, "main_path_ms");
        e->main_path_ms > 0 ? wt_json_uint64(w, e->main_path_ms)
                            : wt_json_null(w);
        wt_json_key(w, "post_boot_ms");
        e->post_boot_ms > 0 ? wt_json_uint64(w, e->post_boot_ms)
                            : wt_json_null(w);
        wt_json_key(w, "kernel_init_ms");
        wt_json_uint64(w, e->kernel_init_ms);
        wt_json_key(w, "is_degraded");
        wt_json_bool(w, e->is_degraded);
        wt_json_key(w, "boot_start_utc");
        if (e->boot_start_utc[0] != '\0') {
            wt_json_string(w, e->boot_start_utc);
        } else {
            wt_json_null(w);
        }
        wt_json_end_object(w);
    }
    wt_json_end_array(w);
    wt_json_end_object(w);

    wt_json_key(w, "components");
    wt_json_begin_array(w);
    for (size_t i = 0; i < boot->component_count; ++i) {
        const WT_BootComponent *c = &boot->components[i];
        wt_json_begin_object(w);
        wt_json_key(w, "name");         wt_json_wstring(w, c->name);
        wt_json_key(w, "detail");       wt_json_wstring(w, c->detail);
        wt_json_key(w, "kind");         wt_json_string(w, wt_boot_component_kind_name(c->kind));
        wt_json_key(w, "event_id");     wt_json_uint64(w, c->event_id);
        wt_json_key(w, "duration_ms");  wt_json_uint64(w, c->duration_ms);
        wt_json_key(w, "start_offset_ms");
        c->start_offset_ms > 0 ? wt_json_uint64(w, c->start_offset_ms)
                               : wt_json_null(w);
        wt_json_key(w, "disk_heavy");   wt_json_bool(w, c->is_disk_heavy);
        wt_json_key(w, "service_matched"); wt_json_bool(w, c->service_matched);
        if (c->service_matched) {
            wt_json_key(w, "service_name"); wt_json_wstring(w, c->service_name);
            wt_json_key(w, "service_state"); wt_json_string(w, c->service_state);
            wt_json_key(w, "service_pid");
            c->service_pid > 0 ? wt_json_uint64(w, c->service_pid)
                               : wt_json_null(w);
        }
        wt_json_end_object(w);
    }
    wt_json_end_array(w);

    wt_json_key(w, "waterfall_total_ms");
    wt_json_uint64(w, boot->waterfall_total_ms);

    if (boot->trace_path[0] != L'\0') {
        wt_json_key(w, "trace_path"); wt_json_wstring(w, boot->trace_path);
    }
    if (boot->etl_event_count > 0) {
        wt_json_key(w, "etl_event_count"); wt_json_uint64(w, boot->etl_event_count);
    }

    wt_json_end_object(w);
}

static void wt_json_emit_updates_object(WT_JsonWriter *w,
                                        const WT_UpdateStatus *u)
{
    wt_json_begin_object(w);
    wt_json_key(w, "available");
    wt_json_bool(w, u != NULL);
    if (u == NULL) {
        wt_json_end_object(w);
        return;
    }

    wt_json_key(w, "reboot_required"); wt_json_bool(w, u->reboot_required);
    wt_json_key(w, "reboot_wu"); wt_json_bool(w, u->reboot_wu);
    wt_json_key(w, "reboot_cbs"); wt_json_bool(w, u->reboot_cbs);
    wt_json_key(w, "reboot_pending_file_rename");
    wt_json_bool(w, u->reboot_pending_file_rename);

    wt_json_key(w, "wu_service_running");
    if (u->wu_service_running < 0) {
        wt_json_null(w);
    } else {
        wt_json_bool(w, u->wu_service_running);
    }

    char ts[32];
    wt_json_key(w, "last_check_utc");
    if (u->last_check_available &&
        wt_format_filetime_iso8601_utc(&u->last_check_utc, ts, sizeof(ts)) == WT_OK) {
        wt_json_string(w, ts);
    } else {
        wt_json_null(w);
    }

    wt_json_key(w, "last_install_utc");
    if (u->last_install_available &&
        wt_format_filetime_iso8601_utc(&u->last_install_utc, ts, sizeof(ts)) == WT_OK) {
        wt_json_string(w, ts);
    } else {
        wt_json_null(w);
    }

    wt_json_key(w, "last_install_title"); wt_json_wstring(w, u->last_install_title);

    wt_json_key(w, "search_available"); wt_json_bool(w, u->search_available);
    wt_json_key(w, "pending_count"); wt_json_uint64(w, u->pending_count);
    wt_json_key(w, "pending_mandatory_count");
    wt_json_uint64(w, u->pending_mandatory_count);

    wt_json_key(w, "pending");
    wt_json_begin_array(w);
    for (unsigned long i = 0; i < u->pending_count; ++i) {
        const WT_PendingUpdate *p = &u->pending[i];
        wt_json_begin_object(w);
        wt_json_key(w, "title"); wt_json_wstring(w, p->title);
        wt_json_key(w, "update_id"); wt_json_wstring(w, p->update_id);
        wt_json_key(w, "mandatory"); wt_json_bool(w, p->mandatory);
        wt_json_key(w, "downloaded"); wt_json_bool(w, p->downloaded);
        wt_json_key(w, "reboot_required"); wt_json_bool(w, p->reboot_required);
        wt_json_end_object(w);
    }
    wt_json_end_array(w);

    if (u->note[0] != L'\0') {
        wt_json_key(w, "note"); wt_json_wstring(w, u->note);
    }
    wt_json_end_object(w);
}

void wt_print_scan_report_json(const WT_ScanReport *report,
                               const WT_RecommendationList *recs, FILE *out)
{
    WT_JsonWriter w;
    wt_json_init(&w, out);

    wt_json_begin_object(&w);
    wt_json_emit_envelope_head(&w, "scan");

    wt_json_key(&w, "scan");
    wt_json_begin_object(&w);
    wt_json_key(&w, "sample_count");
    wt_json_uint64(&w, report->scan_sample_count);
    wt_json_key(&w, "sample_interval_ms");
    wt_json_uint64(&w, report->scan_sample_interval_ms);
    wt_json_key(&w, "confidence");
    wt_json_begin_object(&w);
    wt_json_key(&w, "cpu_ok_samples");
    wt_json_uint64(&w, report->cpu_ok_samples);
    wt_json_key(&w, "cpu_hot_samples");
    wt_json_uint64(&w, report->cpu_hot_samples);
    wt_json_key(&w, "cpu_max_percent");
    if (report->cpu_max_percent >= 0.0) {
        wt_json_double(&w, report->cpu_max_percent);
    } else {
        wt_json_null(&w);
    }
    wt_json_key(&w, "memory_ok_samples");
    wt_json_uint64(&w, report->memory_ok_samples);
    wt_json_key(&w, "memory_pressure_samples");
    wt_json_uint64(&w, report->memory_pressure_samples);
    wt_json_key(&w, "disk_active_ok_samples");
    wt_json_uint64(&w, report->disk_active_ok_samples);
    wt_json_key(&w, "disk_active_hot_samples");
    wt_json_uint64(&w, report->disk_active_hot_samples);
    wt_json_end_object(&w);
    wt_json_end_object(&w);

    /* system */
    wt_json_key(&w, "system");
    wt_json_begin_object(&w);
    wt_json_key(&w, "available"); wt_json_bool(&w, report->os_ok);
    if (report->os_ok) {
        wt_json_key(&w, "os");        wt_json_wstring(&w, report->os.product_name);
        wt_json_key(&w, "arch");      wt_json_wstring(&w, report->os.arch);
        wt_json_key(&w, "hostname");  wt_json_wstring(&w, report->os.hostname);
        wt_json_key(&w, "uptime_ms"); wt_json_uint64(&w, report->os.uptime_ms);
    }
    wt_json_end_object(&w);

    /* cpu */
    wt_json_key(&w, "cpu");
    wt_json_begin_object(&w);
    wt_json_key(&w, "available");
    wt_json_bool(&w, report->cpu_ok && report->cpu.available);
    wt_json_key(&w, "logical_processors");
    wt_json_uint64(&w, report->cpu.logical_processor_count);
    wt_json_key(&w, "total_usage_percent");
    if (report->cpu_ok && report->cpu.available) {
        wt_json_double(&w, report->cpu.total_usage_percent);
    } else {
        wt_json_null(&w);
    }
    wt_json_key(&w, "dpc_percent");
    if (report->cpu_ok && report->cpu.dpc_percent >= 0.0) {
        wt_json_double(&w, report->cpu.dpc_percent);
    } else {
        wt_json_null(&w);
    }
    wt_json_key(&w, "interrupt_percent");
    if (report->cpu_ok && report->cpu.interrupt_percent >= 0.0) {
        wt_json_double(&w, report->cpu.interrupt_percent);
    } else {
        wt_json_null(&w);
    }
    wt_json_key(&w, "kernel_source");
    if (report->cpu_ok && report->cpu.kernel_source_ok &&
        report->cpu.kernel_source[0] != '\0') {
        wt_json_string(&w, report->cpu.kernel_source);
    } else {
        wt_json_null(&w);
    }
    wt_json_key(&w, "kernel_source_kind");
    if (report->cpu_ok && report->cpu.kernel_source_ok) {
        wt_json_string(&w, report->cpu.kernel_source_is_dpc ? "dpc"
                                                           : "interrupt");
    } else {
        wt_json_null(&w);
    }
    wt_json_end_object(&w);

    /* memory */
    wt_json_key(&w, "memory");
    wt_json_begin_object(&w);
    wt_json_key(&w, "available"); wt_json_bool(&w, report->memory_ok);
    if (report->memory_ok) {
        wt_json_key(&w, "total_bytes");     wt_json_uint64(&w, report->memory.total_physical_bytes);
        wt_json_key(&w, "available_bytes"); wt_json_uint64(&w, report->memory.available_physical_bytes);
        wt_json_key(&w, "used_bytes");      wt_json_uint64(&w, report->memory.used_physical_bytes);
        wt_json_key(&w, "used_percent");    wt_json_double(&w, report->memory.used_percent);
        wt_json_key(&w, "commit_ok");
        wt_json_bool(&w, report->memory.commit_ok);
        if (report->memory.commit_ok) {
            wt_json_key(&w, "commit_total_bytes");
            wt_json_uint64(&w, report->memory.commit_total_bytes);
            wt_json_key(&w, "commit_limit_bytes");
            wt_json_uint64(&w, report->memory.commit_limit_bytes);
            wt_json_key(&w, "commit_peak_bytes");
            wt_json_uint64(&w, report->memory.commit_peak_bytes);
            wt_json_key(&w, "commit_percent");
            wt_json_double(&w, report->memory.commit_percent);
        }
        if (report->memory.pagefile_ok) {
            wt_json_key(&w, "commit_available_bytes");
            wt_json_uint64(&w, report->memory.commit_available_bytes);
        }
        wt_json_key(&w, "hard_faults_per_sec");
        if (report->memory.hard_faults_ok &&
            report->memory.hard_faults_per_sec >= 0.0) {
            wt_json_double(&w, report->memory.hard_faults_per_sec);
        } else {
            wt_json_null(&w);
        }
        wt_json_key(&w, "page_faults_per_sec");
        if (report->memory.page_faults_ok &&
            report->memory.page_faults_per_sec >= 0.0) {
            wt_json_double(&w, report->memory.page_faults_per_sec);
        } else {
            wt_json_null(&w);
        }
        wt_json_key(&w, "standby_bytes");
        if (report->memory.standby_ok) {
            wt_json_uint64(&w, report->memory.standby_bytes);
        } else {
            wt_json_null(&w);
        }
        wt_json_key(&w, "modified_bytes");
        if (report->memory.modified_ok) {
            wt_json_uint64(&w, report->memory.modified_bytes);
        } else {
            wt_json_null(&w);
        }
        wt_json_key(&w, "compression_bytes");
        if (report->memory.compression_ok) {
            wt_json_uint64(&w, report->memory.compression_bytes);
        } else {
            wt_json_null(&w);
        }
    }
    wt_json_end_object(&w);

    /* disk */
    wt_json_key(&w, "disk");
    wt_json_begin_object(&w);
    wt_json_key(&w, "available"); wt_json_bool(&w, report->disk_ok);
    wt_json_key(&w, "volumes");
    wt_json_begin_array(&w);
    if (report->disk_ok) {
        for (size_t i = 0; i < report->volume_count; ++i) {
            const WT_DiskVolumeMetrics *v = &report->volumes[i];
            wt_json_begin_object(&w);
            wt_json_key(&w, "root");         wt_json_wstring(&w, v->root_path);
            wt_json_key(&w, "total_bytes");  wt_json_uint64(&w, v->total_bytes);
            wt_json_key(&w, "free_bytes");   wt_json_uint64(&w, v->free_bytes);
            wt_json_key(&w, "free_percent"); wt_json_double(&w, v->free_percent);
            wt_json_key(&w, "active_available");
            wt_json_bool(&w, v->activity_ok);
            wt_json_key(&w, "active_percent");
            if (v->activity_ok) {
                wt_json_double(&w, v->active_percent);
            } else {
                wt_json_null(&w);
            }
            wt_json_key(&w, "throughput_available");
            wt_json_bool(&w, v->throughput_ok);
            wt_json_key(&w, "read_bytes_per_sec");
            if (v->throughput_ok && v->read_bytes_per_sec >= 0.0) {
                wt_json_double(&w, v->read_bytes_per_sec);
            } else {
                wt_json_null(&w);
            }
            wt_json_key(&w, "write_bytes_per_sec");
            if (v->throughput_ok && v->write_bytes_per_sec >= 0.0) {
                wt_json_double(&w, v->write_bytes_per_sec);
            } else {
                wt_json_null(&w);
            }
            wt_json_key(&w, "avg_queue_length");
            if (v->queue_ok && v->avg_queue_length >= 0.0) {
                wt_json_double(&w, v->avg_queue_length);
            } else {
                wt_json_null(&w);
            }
            wt_json_key(&w, "read_latency_ms_p50");
            if (v->read_latency_count > 0 && v->read_latency_ms_p50 >= 0.0) {
                wt_json_double(&w, v->read_latency_ms_p50);
            } else {
                wt_json_null(&w);
            }
            wt_json_key(&w, "read_latency_ms_p95");
            if (v->read_latency_count > 0 && v->read_latency_ms_p95 >= 0.0) {
                wt_json_double(&w, v->read_latency_ms_p95);
            } else {
                wt_json_null(&w);
            }
            wt_json_key(&w, "write_latency_ms_p50");
            if (v->write_latency_count > 0 && v->write_latency_ms_p50 >= 0.0) {
                wt_json_double(&w, v->write_latency_ms_p50);
            } else {
                wt_json_null(&w);
            }
            wt_json_key(&w, "write_latency_ms_p95");
            if (v->write_latency_count > 0 && v->write_latency_ms_p95 >= 0.0) {
                wt_json_double(&w, v->write_latency_ms_p95);
            } else {
                wt_json_null(&w);
            }
            wt_json_end_object(&w);
        }
    }
    wt_json_end_array(&w);
    wt_json_key(&w, "active_available"); wt_json_bool(&w, report->disk_active_ok);
    wt_json_key(&w, "active_percent");
    if (report->disk_active_ok) {
        wt_json_double(&w, report->disk_active_percent);
    } else {
        wt_json_null(&w);
    }
    wt_json_key(&w, "active_max_percent");
    if (report->disk_active_ok && report->disk_active_max_percent >= 0.0) {
        wt_json_double(&w, report->disk_active_max_percent);
    } else {
        wt_json_null(&w);
    }
    wt_json_key(&w, "active_ok_samples");
    wt_json_uint64(&w, (unsigned long long)report->disk_active_ok_samples);
    wt_json_key(&w, "active_hot_samples");
    wt_json_uint64(&w, (unsigned long long)report->disk_active_hot_samples);
    wt_json_key(&w, "throughput_available");
    wt_json_bool(&w, report->disk_throughput_ok);
    wt_json_key(&w, "read_bytes_per_sec");
    if (report->disk_throughput_ok && report->disk_read_bytes_per_sec >= 0.0) {
        wt_json_double(&w, report->disk_read_bytes_per_sec);
    } else {
        wt_json_null(&w);
    }
    wt_json_key(&w, "write_bytes_per_sec");
    if (report->disk_throughput_ok && report->disk_write_bytes_per_sec >= 0.0) {
        wt_json_double(&w, report->disk_write_bytes_per_sec);
    } else {
        wt_json_null(&w);
    }
    wt_json_key(&w, "avg_queue_length");
    if (report->disk_queue_ok && report->disk_avg_queue_length >= 0.0) {
        wt_json_double(&w, report->disk_avg_queue_length);
    } else {
        wt_json_null(&w);
    }
    wt_json_key(&w, "latency_available");
    wt_json_bool(&w, report->disk_latency_ok);
    wt_json_key(&w, "read_latency_ms_p50");
    if (report->disk_read_latency_count > 0 &&
        report->disk_read_latency_ms_p50 >= 0.0) {
        wt_json_double(&w, report->disk_read_latency_ms_p50);
    } else {
        wt_json_null(&w);
    }
    wt_json_key(&w, "read_latency_ms_p95");
    if (report->disk_read_latency_count > 0 &&
        report->disk_read_latency_ms_p95 >= 0.0) {
        wt_json_double(&w, report->disk_read_latency_ms_p95);
    } else {
        wt_json_null(&w);
    }
    wt_json_key(&w, "write_latency_ms_p50");
    if (report->disk_write_latency_count > 0 &&
        report->disk_write_latency_ms_p50 >= 0.0) {
        wt_json_double(&w, report->disk_write_latency_ms_p50);
    } else {
        wt_json_null(&w);
    }
    wt_json_key(&w, "write_latency_ms_p95");
    if (report->disk_write_latency_count > 0 &&
        report->disk_write_latency_ms_p95 >= 0.0) {
        wt_json_double(&w, report->disk_write_latency_ms_p95);
    } else {
        wt_json_null(&w);
    }
    wt_json_key(&w, "latency_samples");
    wt_json_uint64(&w, (unsigned long long)(report->disk_read_latency_count >
                                                     report->disk_write_latency_count
                                                 ? report->disk_read_latency_count
                                                 : report->disk_write_latency_count));
    wt_json_end_object(&w);

    /* gpu / display (Phase 28) */
    wt_json_key(&w, "gpu");
    wt_json_begin_object(&w);
    wt_json_key(&w, "available");
    wt_json_bool(&w, report->gpu_ok);
    wt_json_key(&w, "utilization_available");
    wt_json_bool(&w, report->gpu_ok && report->gpu.utilization_ok);
    wt_json_key(&w, "max_utilization_percent");
    if (report->gpu_ok && report->gpu.utilization_ok &&
        report->gpu.max_utilization_percent >= 0.0) {
        wt_json_double(&w, report->gpu.max_utilization_percent);
    } else {
        wt_json_null(&w);
    }
    wt_json_key(&w, "adapters");
    wt_json_begin_array(&w);
    if (report->gpu_ok && report->gpu.adapters_ok) {
        for (size_t i = 0; i < report->gpu.adapter_count; ++i) {
            const WT_GpuAdapter *a = &report->gpu.adapters[i];
            wt_json_begin_object(&w);
            wt_json_key(&w, "name");
            wt_json_wstring(&w, a->name);
            wt_json_key(&w, "dedicated_bytes");
            wt_json_uint64(&w, a->dedicated_bytes);
            wt_json_key(&w, "shared_bytes");
            wt_json_uint64(&w, a->shared_bytes);
            wt_json_key(&w, "utilization_available");
            wt_json_bool(&w, a->utilization_ok);
            wt_json_key(&w, "utilization_percent");
            if (a->utilization_ok) {
                wt_json_double(&w, a->utilization_percent);
            } else {
                wt_json_null(&w);
            }
            wt_json_key(&w, "processes");
            wt_json_begin_array(&w);
            for (size_t p = 0; p < a->process_count; ++p) {
                const WT_GpuProcessUse *use = &a->processes[p];
                wt_json_begin_object(&w);
                wt_json_key(&w, "pid");
                wt_json_uint64(&w, use->pid);
                wt_json_key(&w, "name");
                if (use->name[0] != L'\0') {
                    wt_json_wstring(&w, use->name);
                } else {
                    wt_json_null(&w);
                }
                wt_json_key(&w, "engine_percent");
                wt_json_double(&w, use->engine_percent);
                wt_json_end_object(&w);
            }
            wt_json_end_array(&w);
            wt_json_end_object(&w);
        }
    }
    wt_json_end_array(&w);
    wt_json_key(&w, "display");
    wt_json_begin_object(&w);
    wt_json_key(&w, "available");
    wt_json_bool(&w, report->gpu_ok && report->gpu.display.available);
    if (report->gpu_ok && report->gpu.display.available) {
        wt_json_key(&w, "count");
        wt_json_uint64(&w, report->gpu.display.display_count);
        wt_json_key(&w, "primary_width");
        wt_json_uint64(&w, report->gpu.display.primary_width);
        wt_json_key(&w, "primary_height");
        wt_json_uint64(&w, report->gpu.display.primary_height);
        wt_json_key(&w, "monitors");
        wt_json_begin_array(&w);
        for (unsigned int mi = 0; mi < report->gpu.display.monitor_count; ++mi) {
            const WT_DisplayMonitor *mon = &report->gpu.display.monitors[mi];
            wt_json_begin_object(&w);
            wt_json_key(&w, "name");
            if (mon->name[0] != L'\0') {
                wt_json_wstring(&w, mon->name);
            } else {
                wt_json_null(&w);
            }
            wt_json_key(&w, "width");
            wt_json_uint64(&w, mon->width);
            wt_json_key(&w, "height");
            wt_json_uint64(&w, mon->height);
            wt_json_key(&w, "refresh_hz");
            if (mon->refresh_hz >= 0.0) {
                wt_json_double(&w, mon->refresh_hz);
            } else {
                wt_json_null(&w);
            }
            wt_json_key(&w, "hdr_supported");
            if (mon->hdr_ok) {
                wt_json_bool(&w, mon->hdr_supported);
            } else {
                wt_json_null(&w);
            }
            wt_json_key(&w, "hdr_enabled");
            if (mon->hdr_ok) {
                wt_json_bool(&w, mon->hdr_enabled);
            } else {
                wt_json_null(&w);
            }
            wt_json_key(&w, "primary");
            wt_json_bool(&w, mon->primary);
            wt_json_end_object(&w);
        }
        wt_json_end_array(&w);
    }
    wt_json_end_object(&w);
    wt_json_end_object(&w);

    /* audio endpoints (phase 66) */
    wt_json_key(&w, "audio");
    wt_json_begin_object(&w);
    wt_json_key(&w, "available");
    wt_json_bool(&w, report->audio_ok && report->audio.available);
    wt_json_key(&w, "any_exclusive");
    if (report->audio_ok && report->audio.available) {
        wt_json_bool(&w, report->audio.any_exclusive);
        wt_json_key(&w, "endpoints");
        wt_json_begin_array(&w);
        for (unsigned int ai = 0; ai < report->audio.endpoint_count; ++ai) {
            const WT_AudioEndpoint *ep = &report->audio.endpoints[ai];
            wt_json_begin_object(&w);
            wt_json_key(&w, "name");
            if (ep->name[0] != L'\0') {
                wt_json_wstring(&w, ep->name);
            } else {
                wt_json_null(&w);
            }
            wt_json_key(&w, "flow");
            wt_json_string(&w, ep->render ? "render" : "capture");
            wt_json_key(&w, "default");
            wt_json_bool(&w, ep->default_device);
            wt_json_key(&w, "exclusive");
            if (ep->probed) {
                wt_json_bool(&w, ep->exclusive);
            } else {
                wt_json_null(&w);
            }
            wt_json_key(&w, "exclusive_only");
            if (ep->probed) {
                wt_json_bool(&w, ep->exclusive_only);
            } else {
                wt_json_null(&w);
            }
            wt_json_end_object(&w);
        }
        wt_json_end_array(&w);
    } else {
        wt_json_null(&w);
    }
    wt_json_end_object(&w);

    /* Windows Search catalog (phase 67). Read-only; Search is not disabled. */
    wt_json_key(&w, "search");
    wt_json_begin_object(&w);
    wt_json_key(&w, "available");
    wt_json_bool(&w, report->search_ok && report->search.available);
    wt_json_key(&w, "service_running");
    if (report->search_ok && report->search.service_running >= 0) {
        wt_json_bool(&w, report->search.service_running);
    } else {
        wt_json_null(&w);
    }
    wt_json_key(&w, "status");
    if (report->search_ok && report->search.status_ok) {
        wt_json_string(&w, wt_search_status_token(report->search.status));
    } else {
        wt_json_null(&w);
    }
    wt_json_key(&w, "paused_reason");
    if (report->search_ok && report->search.paused_reason >= 0) {
        wt_json_string(&w, wt_search_pause_token(report->search.paused_reason));
    } else {
        wt_json_null(&w);
    }
    wt_json_key(&w, "items_indexed");
    if (report->search_ok && report->search.items_ok &&
        report->search.items_indexed >= 0) {
        wt_json_uint64(&w, (unsigned long long)report->search.items_indexed);
    } else {
        wt_json_null(&w);
    }
    wt_json_key(&w, "backlog_items");
    if (report->search_ok && report->search.backlog_ok &&
        report->search.backlog_items >= 0) {
        wt_json_uint64(&w, (unsigned long long)report->search.backlog_items);
    } else {
        wt_json_null(&w);
    }
    wt_json_key(&w, "incremental_count");
    if (report->search_ok && report->search.backlog_ok &&
        report->search.incremental_count >= 0) {
        wt_json_uint64(&w, (unsigned long long)report->search.incremental_count);
    } else {
        wt_json_null(&w);
    }
    wt_json_key(&w, "notification_count");
    if (report->search_ok && report->search.backlog_ok &&
        report->search.notification_count >= 0) {
        wt_json_uint64(&w,
                       (unsigned long long)report->search.notification_count);
    } else {
        wt_json_null(&w);
    }
    wt_json_key(&w, "high_priority_count");
    if (report->search_ok && report->search.backlog_ok &&
        report->search.high_priority_count >= 0) {
        wt_json_uint64(&w,
                       (unsigned long long)report->search.high_priority_count);
    } else {
        wt_json_null(&w);
    }
    wt_json_end_object(&w);

    /* Defender real-time status (phase 68). A fact only; no disable action. */
    wt_json_key(&w, "defender");
    wt_json_begin_object(&w);
    wt_json_key(&w, "available");
    wt_json_bool(&w, report->defender_ok && report->defender.available);
    wt_json_key(&w, "realtime_protection");
    if (report->defender_ok && report->defender.realtime_ok) {
        wt_json_bool(&w, report->defender.realtime_protection);
    } else {
        wt_json_null(&w);
    }
    wt_json_key(&w, "antivirus_enabled");
    if (report->defender_ok && report->defender.antivirus_ok) {
        wt_json_bool(&w, report->defender.antivirus_enabled);
    } else {
        wt_json_null(&w);
    }
    wt_json_key(&w, "service_enabled");
    if (report->defender_ok && report->defender.service_ok) {
        wt_json_bool(&w, report->defender.service_enabled);
    } else {
        wt_json_null(&w);
    }
    wt_json_key(&w, "signature_age_days");
    if (report->defender_ok && report->defender.signature_age_ok &&
        report->defender.signature_age_days >= 0) {
        wt_json_uint64(&w, (unsigned long long)report->defender.signature_age_days);
    } else {
        wt_json_null(&w);
    }
    wt_json_end_object(&w);

    /* Per-adapter throughput (phase 69), including VPN and virtual switches. */
    wt_json_key(&w, "network");
    wt_json_begin_object(&w);
    wt_json_key(&w, "available");
    wt_json_bool(&w, report->network_ok);
    wt_json_key(&w, "interface_count");
    if (report->network_ok) {
        wt_json_uint64(&w, report->network.interface_count);
    } else {
        wt_json_null(&w);
    }
    wt_json_key(&w, "recv_bytes_per_sec");
    if (report->network_ok && report->network.recv_bytes_per_sec >= 0.0) {
        wt_json_double(&w, report->network.recv_bytes_per_sec);
    } else {
        wt_json_null(&w);
    }
    wt_json_key(&w, "send_bytes_per_sec");
    if (report->network_ok && report->network.send_bytes_per_sec >= 0.0) {
        wt_json_double(&w, report->network.send_bytes_per_sec);
    } else {
        wt_json_null(&w);
    }
    wt_json_key(&w, "adapters");
    wt_json_begin_array(&w);
    if (report->network_ok) {
        for (unsigned int ni = 0; ni < report->network.adapter_count; ++ni) {
            const WT_NetAdapter *adapter = &report->network.adapters[ni];
            wt_json_begin_object(&w);
            wt_json_key(&w, "name");
            if (adapter->name[0] != L'\0') {
                wt_json_wstring(&w, adapter->name);
            } else {
                wt_json_null(&w);
            }
            wt_json_key(&w, "kind");
            wt_json_string(&w, wt_net_adapter_kind_token(adapter->kind));
            wt_json_key(&w, "recv_bytes_per_sec");
            if (adapter->recv_bytes_per_sec >= 0.0) {
                wt_json_double(&w, adapter->recv_bytes_per_sec);
            } else {
                wt_json_null(&w);
            }
            wt_json_key(&w, "send_bytes_per_sec");
            if (adapter->send_bytes_per_sec >= 0.0) {
                wt_json_double(&w, adapter->send_bytes_per_sec);
            } else {
                wt_json_null(&w);
            }
            wt_json_end_object(&w);
        }
    }
    wt_json_end_array(&w);
    wt_json_end_object(&w);

    /* power */
    wt_json_key(&w, "power");
    wt_json_begin_object(&w);
    wt_json_key(&w, "available"); wt_json_bool(&w, report->power_ok);
    if (report->power_ok) {
        wt_json_key(&w, "plan");
        wt_json_string(&w, wt_power_scheme_name(report->power.scheme));
        wt_json_key(&w, "plan_name"); wt_json_wstring(&w, report->power.active_name);
        wt_json_key(&w, "on_ac");
        if (report->power.on_ac < 0) {
            wt_json_null(&w);
        } else {
            wt_json_bool(&w, report->power.on_ac);
        }
        wt_json_key(&w, "battery_percent");
        if (report->power.battery_percent < 0) {
            wt_json_null(&w);
        } else {
            wt_json_uint64(&w, (unsigned long long)report->power.battery_percent);
        }
        wt_json_key(&w, "battery_present");
        if (report->power.battery_present < 0) {
            wt_json_null(&w);
        } else {
            wt_json_bool(&w, report->power.battery_present);
        }
        wt_json_key(&w, "charging");
        if (report->power.charging < 0) {
            wt_json_null(&w);
        } else {
            wt_json_bool(&w, report->power.charging);
        }
        wt_json_key(&w, "discharging");
        if (report->power.discharging < 0) {
            wt_json_null(&w);
        } else {
            wt_json_bool(&w, report->power.discharging);
        }
        wt_json_key(&w, "rate_mw");
        if (report->power.rate_ok) {
            wt_json_double(&w, (double)report->power.rate_mw);
        } else {
            wt_json_null(&w);
        }
        wt_json_key(&w, "estimated_seconds");
        if (report->power.estimated_seconds >= 0) {
            wt_json_uint64(&w, (unsigned long long)report->power.estimated_seconds);
        } else {
            wt_json_null(&w);
        }
        wt_json_key(&w, "processor_max_pct_ac");
        if (report->power.processor_max_pct_ac >= 0) {
            wt_json_uint64(&w,
                           (unsigned long long)report->power.processor_max_pct_ac);
        } else {
            wt_json_null(&w);
        }
        wt_json_key(&w, "processor_max_pct_dc");
        if (report->power.processor_max_pct_dc >= 0) {
            wt_json_uint64(&w,
                           (unsigned long long)report->power.processor_max_pct_dc);
        } else {
            wt_json_null(&w);
        }
        wt_json_key(&w, "processor_capped");
        wt_json_bool(&w, report->power.processor_capped);
        {
            int mode_ok = 0;
            WT_PowerMode mode = wt_power_active_mode(&report->power, &mode_ok);
            wt_json_key(&w, "power_mode");
            if (mode_ok) {
                wt_json_string(&w, wt_power_mode_token(mode));
            } else {
                wt_json_null(&w);
            }
            wt_json_key(&w, "power_mode_ac");
            if (report->power.mode_ac_ok) {
                wt_json_string(&w, wt_power_mode_token(report->power.mode_ac));
            } else {
                wt_json_null(&w);
            }
            wt_json_key(&w, "power_mode_dc");
            if (report->power.mode_dc_ok) {
                wt_json_string(&w, wt_power_mode_token(report->power.mode_dc));
            } else {
                wt_json_null(&w);
            }
        }
    }
    wt_json_end_object(&w);

    /* boot (Phase 10) */
    wt_json_key(&w, "boot");
    if (report->boot_ok) {
        wt_json_emit_boot_object(&w, &report->boot);
    } else {
        wt_json_begin_object(&w);
        wt_json_key(&w, "available"); wt_json_bool(&w, 0);
        wt_json_end_object(&w);
    }

    /* updates (Phase 13) */
    wt_json_key(&w, "updates");
    if (report->updates_ok) {
        wt_json_emit_updates_object(&w, &report->updates);
    } else {
        wt_json_begin_object(&w);
        wt_json_key(&w, "available"); wt_json_bool(&w, 0);
        wt_json_end_object(&w);
    }

    /* processes */
    wt_json_key(&w, "processes");
    wt_json_begin_object(&w);
    wt_json_key(&w, "available"); wt_json_bool(&w, report->processes_ok);
    wt_json_key(&w, "top");
    wt_json_begin_array(&w);
    if (report->processes_ok) {
        for (size_t i = 0; i < report->top_process_count; ++i) {
            wt_json_emit_process(&w, &report->top_processes[i]);
        }
    }
    wt_json_end_array(&w);
    wt_json_key(&w, "short_lived");
    wt_json_begin_array(&w);
    if (report->processes_ok) {
        for (size_t si = 0; si < report->short_lived_count; ++si) {
            const WT_ShortLivedProcess *lived = &report->short_lived[si];
            wt_json_begin_object(&w);
            wt_json_key(&w, "pid");
            wt_json_uint64(&w, lived->pid);
            wt_json_key(&w, "parent_pid");
            wt_json_uint64(&w, lived->parent_pid);
            wt_json_key(&w, "name");
            if (lived->name[0] != L'\0') {
                wt_json_wstring(&w, lived->name);
            } else {
                wt_json_null(&w);
            }
            wt_json_key(&w, "exited");
            wt_json_bool(&w, lived->exited);
            wt_json_end_object(&w);
        }
    }
    wt_json_end_array(&w);
    wt_json_end_object(&w);

    /* collector timing (Phase 71) */
    wt_json_key(&w, "timing");
    wt_json_begin_object(&w);
    wt_json_key(&w, "collectors");
    wt_json_begin_array(&w);
    {
        int id;
        unsigned long long total_ms = 0;
        for (id = 0; id < WT_COLLECTOR_COUNT; ++id) {
            wt_json_begin_object(&w);
            wt_json_key(&w, "name");
            wt_json_string(&w, wt_collector_name(id));
            wt_json_key(&w, "duration_ms");
            wt_json_uint64(&w, report->collector_ms[id]);
            wt_json_end_object(&w);
            total_ms += report->collector_ms[id];
        }
        wt_json_end_array(&w);
        wt_json_key(&w, "total_ms");
        wt_json_uint64(&w, total_ms);
    }
    wt_json_end_object(&w);

    /* recommendations */
    wt_json_emit_recommendations_array(&w, recs);

    wt_json_end_object(&w);
    wt_json_finish(&w);
}

void wt_print_recommendations_json(const WT_RecommendationList *recs, FILE *out)
{
    WT_JsonWriter w;
    wt_json_init(&w, out);

    wt_json_begin_object(&w);
    wt_json_emit_envelope_head(&w, "recommendations");
    wt_json_emit_recommendations_array(&w, recs);
    wt_json_end_object(&w);
    wt_json_finish(&w);
}

void wt_print_startup_json(const WT_StartupEntry *items, size_t count, FILE *out)
{
    WT_JsonWriter w;
    wt_json_init(&w, out);

    wt_json_begin_object(&w);
    wt_json_emit_envelope_head(&w, "startup");
    wt_json_key(&w, "startup");
    wt_json_begin_array(&w);
    for (size_t i = 0; i < count; ++i) {
        const WT_StartupEntry *e = &items[i];
        wt_json_begin_object(&w);
        wt_json_key(&w, "id");      wt_json_wstring(&w, e->id);
        wt_json_key(&w, "name");    wt_json_wstring(&w, e->name);
        wt_json_key(&w, "source");  wt_json_string(&w, wt_startup_source_name(e->source));
        wt_json_key(&w, "command"); wt_json_wstring(&w, e->command);
        wt_json_key(&w, "enabled"); wt_json_bool(&w, e->enabled);
        wt_json_key(&w, "impact");  wt_json_string(&w, wt_startup_impact_name(e->impact));
        wt_json_key(&w, "impact_score"); wt_json_uint64(&w, (unsigned long long)e->impact_score);
        wt_json_key(&w, "impact_confidence");
        wt_json_uint64(&w, (unsigned long long)e->impact_confidence);
        wt_json_key(&w, "measured_available"); wt_json_bool(&w, e->measured_available);
        wt_json_key(&w, "measured_ms");
        if (e->measured_available) {
            wt_json_uint64(&w, e->measured_ms);
        } else {
            wt_json_null(&w);
        }
        wt_json_emit_identity(&w, &e->identity);
        wt_json_end_object(&w);
    }
    wt_json_end_array(&w);
    wt_json_end_object(&w);
    wt_json_finish(&w);
}

void wt_print_tasks_json(const WT_ScheduledTask *items, size_t count, FILE *out)
{
    WT_JsonWriter w;
    wt_json_init(&w, out);

    wt_json_begin_object(&w);
    wt_json_emit_envelope_head(&w, "tasks");
    wt_json_key(&w, "tasks");
    wt_json_begin_array(&w);
    for (size_t i = 0; i < count; ++i) {
        const WT_ScheduledTask *t = &items[i];
        wt_json_begin_object(&w);
        wt_json_key(&w, "id");           wt_json_wstring(&w, t->id);
        wt_json_key(&w, "name");         wt_json_wstring(&w, t->name);
        wt_json_key(&w, "path");         wt_json_wstring(&w, t->path);
        wt_json_key(&w, "command");      wt_json_wstring(&w, t->command);
        wt_json_key(&w, "author");       wt_json_wstring(&w, t->author);
        wt_json_key(&w, "enabled");       wt_json_bool(&w, t->enabled);
        wt_json_key(&w, "trigger");      wt_json_string(&w, wt_task_trigger_name(t->trigger_kind));
        wt_json_key(&w, "delay_seconds"); wt_json_uint64(&w, t->delay_seconds);
        wt_json_key(&w, "impact");       wt_json_string(&w, wt_startup_impact_name(t->impact));
        wt_json_key(&w, "impact_score"); wt_json_uint64(&w, (unsigned long long)t->impact_score);
        wt_json_key(&w, "impact_confidence");
        wt_json_uint64(&w, (unsigned long long)t->impact_confidence);
        wt_json_key(&w, "protected");    wt_json_bool(&w, t->is_microsoft);
        wt_json_key(&w, "measured_available"); wt_json_bool(&w, t->measured_available);
        wt_json_key(&w, "measured_ms");
        if (t->measured_available) {
            wt_json_uint64(&w, t->measured_ms);
        } else {
            wt_json_null(&w);
        }
        wt_json_end_object(&w);
    }
    wt_json_end_array(&w);
    wt_json_end_object(&w);
    wt_json_finish(&w);
}

void wt_print_services_json(const WT_ServiceInfo *items, size_t count, FILE *out)
{
    WT_JsonWriter w;
    wt_json_init(&w, out);

    wt_json_begin_object(&w);
    wt_json_emit_envelope_head(&w, "services");
    wt_json_key(&w, "services");
    wt_json_begin_array(&w);
    for (size_t i = 0; i < count; ++i) {
        const WT_ServiceInfo *s = &items[i];
        wt_json_begin_object(&w);
        wt_json_key(&w, "name");         wt_json_wstring(&w, s->name);
        wt_json_key(&w, "display_name"); wt_json_wstring(&w, s->display_name);
        wt_json_key(&w, "state");        wt_json_string(&w, wt_service_state_name(s->state));
        wt_json_key(&w, "start_type");   wt_json_string(&w, wt_service_start_type_name(s->start_type));
        wt_json_key(&w, "pid");
        if (s->pid == 0) {
            wt_json_null(&w);
        } else {
            wt_json_uint64(&w, s->pid);
        }
        wt_json_key(&w, "configured_image");
        if (s->image_path[0] != L'\0') {
            wt_json_wstring(&w, s->image_path);
        } else {
            wt_json_null(&w);
        }
        wt_json_emit_identity(&w, &s->identity);
        wt_json_end_object(&w);
    }
    wt_json_end_array(&w);
    wt_json_end_object(&w);
    wt_json_finish(&w);
}

void wt_print_boot_json(const WT_BootReport *boot, FILE *out)
{
    WT_JsonWriter w;
    wt_json_init(&w, out);

    wt_json_begin_object(&w);
    wt_json_emit_envelope_head(&w, "boot");
    wt_json_key(&w, "boot");
    wt_json_emit_boot_object(&w, boot);
    wt_json_end_object(&w);
    wt_json_finish(&w);
}

void wt_print_updates_json(const WT_UpdateStatus *status, FILE *out)
{
    WT_JsonWriter w;
    wt_json_init(&w, out);

    wt_json_begin_object(&w);
    wt_json_emit_envelope_head(&w, "updates");
    wt_json_key(&w, "updates");
    wt_json_emit_updates_object(&w, status);
    wt_json_end_object(&w);
    wt_json_finish(&w);
}

static const char *wt_json_blocker_kind(WT_BlockerKind kind)
{
    switch (kind) {
    case WT_BLOCKER_SHUTDOWN:  return "shutdown";
    case WT_BLOCKER_FILE_LOCK: return "file_lock";
    default:                   return "unknown";
    }
}

static void wt_json_emit_blockers_object(WT_JsonWriter *w,
                                         const WT_BlockerReport *r)
{
    wt_json_begin_object(w);
    wt_json_key(w, "available");
    wt_json_bool(w, r != NULL);
    if (r == NULL) {
        wt_json_end_object(w);
        return;
    }

    wt_json_key(w, "reboot_pending"); wt_json_bool(w, r->reboot_pending);
    wt_json_key(w, "reboot_wu"); wt_json_bool(w, r->reboot_wu);
    wt_json_key(w, "reboot_cbs"); wt_json_bool(w, r->reboot_cbs);
    wt_json_key(w, "reboot_pending_file_rename");
    wt_json_bool(w, r->reboot_pending_file_rename);
    wt_json_key(w, "pending_rename_file_count");
    wt_json_uint64(w, r->pending_rename_file_count);

    wt_json_key(w, "process_blockers");
    wt_json_begin_array(w);
    for (unsigned long i = 0; i < r->process_blocker_count; ++i) {
        const WT_BlockerProcess *b = &r->process_blockers[i];
        wt_json_begin_object(w);
        wt_json_key(w, "pid"); wt_json_uint64(w, b->pid);
        wt_json_key(w, "name"); wt_json_wstring(w, b->name);
        wt_json_key(w, "app_name"); wt_json_wstring(w, b->app_name);
        wt_json_key(w, "kind"); wt_json_string(w, wt_json_blocker_kind(b->kind));
        wt_json_key(w, "reason"); wt_json_wstring(w, b->reason);
        wt_json_end_object(w);
    }
    wt_json_end_array(w);

    wt_json_key(w, "locked_files");
    wt_json_begin_array(w);
    for (unsigned long i = 0; i < r->locked_file_count; ++i) {
        const WT_LockedFile *lf = &r->locked_files[i];
        wt_json_begin_object(w);
        wt_json_key(w, "path"); wt_json_wstring(w, lf->path);
        wt_json_key(w, "processes");
        wt_json_begin_array(w);
        for (unsigned long p = 0; p < lf->process_count; ++p) {
            wt_json_begin_object(w);
            wt_json_key(w, "pid"); wt_json_uint64(w, lf->pids[p]);
            wt_json_key(w, "name"); wt_json_wstring(w, lf->process_names[p]);
            wt_json_end_object(w);
        }
        wt_json_end_array(w);
        wt_json_end_object(w);
    }
    wt_json_end_array(w);

    if (r->note[0] != L'\0') {
        wt_json_key(w, "note"); wt_json_wstring(w, r->note);
    }
    wt_json_end_object(w);
}

void wt_print_blockers_json(const WT_BlockerReport *report, FILE *out)
{
    WT_JsonWriter w;
    wt_json_init(&w, out);

    wt_json_begin_object(&w);
    wt_json_emit_envelope_head(&w, "blockers");
    wt_json_key(&w, "blockers");
    wt_json_emit_blockers_object(&w, report);
    wt_json_end_object(&w);
    wt_json_finish(&w);
}

void wt_print_storage_json(const WT_StorageHealthReport *report, FILE *out)
{
    WT_JsonWriter w;
    size_t i;

    wt_json_init(&w, out);
    wt_json_begin_object(&w);
    wt_json_emit_envelope_head(&w, "storage");
    wt_json_key(&w, "storage");
    wt_json_begin_object(&w);
    wt_json_key(&w, "disk_count");
    wt_json_uint64(&w, report != NULL ? (unsigned long long)report->disk_count
                                      : 0ull);
    wt_json_key(&w, "any_degraded");
    wt_json_bool(&w, report != NULL && report->any_degraded);
    wt_json_key(&w, "any_warning");
    wt_json_bool(&w, report != NULL && report->any_warning);
    wt_json_key(&w, "any_unavailable");
    wt_json_bool(&w, report != NULL && report->any_unavailable);
    if (report != NULL && report->note[0] != L'\0') {
        wt_json_key(&w, "note");
        wt_json_wstring(&w, report->note);
    }
    wt_json_key(&w, "disks");
    wt_json_begin_array(&w);
    if (report != NULL) {
        for (i = 0; i < report->disk_count; ++i) {
            const WT_StorageDiskHealth *d = &report->disks[i];
            wt_json_begin_object(&w);
            wt_json_key(&w, "physical_drive");
            wt_json_uint64(&w, d->physical_drive);
            wt_json_key(&w, "status");
            wt_json_string(&w, wt_storage_health_status_name(d->status));
            wt_json_key(&w, "predict_failure");
            if (d->predict_failure < 0) {
                wt_json_null(&w);
            } else {
                wt_json_bool(&w, d->predict_failure != 0);
            }
            wt_json_key(&w, "model");
            wt_json_wstring(&w, d->model);
            wt_json_key(&w, "serial");
            wt_json_wstring(&w, d->serial);
            wt_json_key(&w, "bus_type");
            wt_json_wstring(&w, d->bus_type);
            wt_json_key(&w, "media_hint");
            wt_json_wstring(&w, d->media_hint);
            wt_json_key(&w, "descriptor_ok");
            wt_json_bool(&w, d->descriptor_ok);
            wt_json_key(&w, "predict_ok");
            wt_json_bool(&w, d->predict_ok);
            wt_json_key(&w, "temperature_c");
            if (d->temperature_ok) {
                wt_json_double(&w, (double)d->temperature_c);
            } else {
                wt_json_null(&w);
            }
            wt_json_key(&w, "warning_temperature_c");
            if (d->warning_temperature_ok) {
                wt_json_double(&w, (double)d->warning_temperature_c);
            } else {
                wt_json_null(&w);
            }
            wt_json_key(&w, "critical_temperature_c");
            if (d->critical_temperature_ok) {
                wt_json_double(&w, (double)d->critical_temperature_c);
            } else {
                wt_json_null(&w);
            }
            wt_json_key(&w, "spare_percent");
            if (d->smart_ok && d->spare_percent >= 0) {
                wt_json_uint64(&w, (unsigned long long)d->spare_percent);
            } else {
                wt_json_null(&w);
            }
            wt_json_key(&w, "spare_threshold_percent");
            if (d->smart_ok && d->spare_threshold_percent >= 0) {
                wt_json_uint64(&w, (unsigned long long)d->spare_threshold_percent);
            } else {
                wt_json_null(&w);
            }
            wt_json_key(&w, "percentage_used");
            if (d->smart_ok && d->percentage_used >= 0) {
                wt_json_uint64(&w, (unsigned long long)d->percentage_used);
            } else {
                wt_json_null(&w);
            }
            wt_json_key(&w, "critical_warning");
            if (d->smart_ok && d->critical_warning >= 0) {
                wt_json_uint64(&w, (unsigned long long)d->critical_warning);
            } else {
                wt_json_null(&w);
            }
            if (d->note[0] != L'\0') {
                wt_json_key(&w, "note");
                wt_json_wstring(&w, d->note);
            }
            wt_json_end_object(&w);
        }
    }
    wt_json_end_array(&w);
    wt_json_end_object(&w);
    wt_json_key(&w, "safety");
    wt_json_begin_object(&w);
    wt_json_key(&w, "read_only");
    wt_json_bool(&w, 1);
    wt_json_key(&w, "never_wipe_format_repair");
    wt_json_bool(&w, 1);
    wt_json_end_object(&w);
    wt_json_end_object(&w);
    wt_json_finish(&w);
}

void wt_print_reliability_json(const WT_ReliabilityReport *report, FILE *out)
{
    WT_JsonWriter w;
    size_t i;

    wt_json_init(&w, out);
    wt_json_begin_object(&w);
    wt_json_emit_envelope_head(&w, "reliability");
    wt_json_key(&w, "reliability");
    wt_json_begin_object(&w);
    wt_json_key(&w, "lookback_days");
    wt_json_uint64(&w, report != NULL ? (unsigned long long)report->lookback_days
                                      : 0ull);
    wt_json_key(&w, "events_ok");
    wt_json_bool(&w, report != NULL && report->events_ok);
    wt_json_key(&w, "dumps_ok");
    wt_json_bool(&w, report != NULL && report->dumps_ok);
    wt_json_key(&w, "kernel_power_count");
    wt_json_uint64(&w, report != NULL ? report->kernel_power_count : 0ull);
    wt_json_key(&w, "unexpected_shutdown_count");
    wt_json_uint64(&w, report != NULL ? report->unexpected_shutdown_count : 0ull);
    wt_json_key(&w, "bugcheck_count");
    wt_json_uint64(&w, report != NULL ? report->bugcheck_count : 0ull);
    wt_json_key(&w, "app_crash_count");
    wt_json_uint64(&w, report != NULL ? report->app_crash_count : 0ull);
    wt_json_key(&w, "app_hang_count");
    wt_json_uint64(&w, report != NULL ? report->app_hang_count : 0ull);
    wt_json_key(&w, "wer_report_count");
    wt_json_uint64(&w, report != NULL ? report->wer_report_count : 0ull);
    if (report != NULL && report->last_unexpected_utc[0] != '\0') {
        wt_json_key(&w, "last_unexpected_utc");
        wt_json_string(&w, report->last_unexpected_utc);
    }
    if (report != NULL && report->last_bugcheck_utc[0] != '\0') {
        wt_json_key(&w, "last_bugcheck_utc");
        wt_json_string(&w, report->last_bugcheck_utc);
        wt_json_key(&w, "last_bugcheck_detail");
        wt_json_wstring(&w, report->last_bugcheck_detail);
    }
    wt_json_key(&w, "recent_events");
    wt_json_begin_array(&w);
    if (report != NULL) {
        for (i = 0; i < report->recent_count; ++i) {
            const WT_ReliabilityEvent *e = &report->recent[i];
            wt_json_begin_object(&w);
            wt_json_key(&w, "kind");
            wt_json_string(&w, wt_reliability_kind_name(e->kind));
            wt_json_key(&w, "event_id");
            wt_json_uint64(&w, e->event_id);
            wt_json_key(&w, "time_utc");
            wt_json_string(&w, e->time_utc);
            wt_json_key(&w, "detail");
            wt_json_wstring(&w, e->detail);
            wt_json_end_object(&w);
        }
    }
    wt_json_end_array(&w);
    wt_json_key(&w, "crash_apps");
    wt_json_begin_array(&w);
    if (report != NULL) {
        for (i = 0; i < report->crash_app_count; ++i) {
            wt_json_begin_object(&w);
            wt_json_key(&w, "name");
            wt_json_wstring(&w, report->crash_apps[i].name);
            wt_json_key(&w, "count");
            wt_json_uint64(&w, report->crash_apps[i].count);
            wt_json_end_object(&w);
        }
    }
    wt_json_end_array(&w);
    wt_json_key(&w, "dump_metadata");
    wt_json_begin_array(&w);
    if (report != NULL) {
        for (i = 0; i < report->dump_meta_count; ++i) {
            const WT_ReliabilityDumpMeta *d = &report->dumps[i];
            wt_json_begin_object(&w);
            wt_json_key(&w, "name");
            wt_json_wstring(&w, d->name);
            wt_json_key(&w, "location");
            wt_json_wstring(&w, d->location);
            wt_json_key(&w, "size_bytes");
            wt_json_uint64(&w, d->size_bytes);
            wt_json_key(&w, "modified_utc");
            wt_json_string(&w, d->modified_utc);
            wt_json_key(&w, "is_directory");
            wt_json_bool(&w, d->is_directory);
            wt_json_end_object(&w);
        }
    }
    wt_json_end_array(&w);
    if (report != NULL && report->note[0] != L'\0') {
        wt_json_key(&w, "note");
        wt_json_wstring(&w, report->note);
    }
    wt_json_end_object(&w);
    wt_json_key(&w, "safety");
    wt_json_begin_object(&w);
    wt_json_key(&w, "read_only");
    wt_json_bool(&w, 1);
    wt_json_key(&w, "never_open_dump_contents");
    wt_json_bool(&w, 1);
    wt_json_key(&w, "never_upload_dumps");
    wt_json_bool(&w, 1);
    wt_json_key(&w, "never_claim_repair");
    wt_json_bool(&w, 1);
    wt_json_end_object(&w);
    wt_json_end_object(&w);
    wt_json_finish(&w);
}

void wt_print_memory_json(const WT_MemoryMetrics *m, FILE *out)
{
    WT_JsonWriter w;

    wt_json_init(&w, out);
    wt_json_begin_object(&w);
    wt_json_emit_envelope_head(&w, "memory");
    wt_json_key(&w, "memory");
    wt_json_begin_object(&w);
    if (m != NULL) {
        wt_json_key(&w, "total_bytes");
        wt_json_uint64(&w, m->total_physical_bytes);
        wt_json_key(&w, "available_bytes");
        wt_json_uint64(&w, m->available_physical_bytes);
        wt_json_key(&w, "used_bytes");
        wt_json_uint64(&w, m->used_physical_bytes);
        wt_json_key(&w, "used_percent");
        wt_json_double(&w, m->used_percent);
        wt_json_key(&w, "commit_ok");
        wt_json_bool(&w, m->commit_ok);
        if (m->commit_ok) {
            wt_json_key(&w, "commit_total_bytes");
            wt_json_uint64(&w, m->commit_total_bytes);
            wt_json_key(&w, "commit_limit_bytes");
            wt_json_uint64(&w, m->commit_limit_bytes);
            wt_json_key(&w, "commit_peak_bytes");
            wt_json_uint64(&w, m->commit_peak_bytes);
            wt_json_key(&w, "commit_percent");
            wt_json_double(&w, m->commit_percent);
        }
        if (m->pagefile_ok) {
            wt_json_key(&w, "commit_available_bytes");
            wt_json_uint64(&w, m->commit_available_bytes);
        }
        wt_json_key(&w, "hard_faults_per_sec");
        if (m->hard_faults_ok && m->hard_faults_per_sec >= 0.0) {
            wt_json_double(&w, m->hard_faults_per_sec);
        } else {
            wt_json_null(&w);
        }
        wt_json_key(&w, "page_faults_per_sec");
        if (m->page_faults_ok && m->page_faults_per_sec >= 0.0) {
            wt_json_double(&w, m->page_faults_per_sec);
        } else {
            wt_json_null(&w);
        }
        wt_json_key(&w, "standby_bytes");
        if (m->standby_ok) {
            wt_json_uint64(&w, m->standby_bytes);
        } else {
            wt_json_null(&w);
        }
        wt_json_key(&w, "modified_bytes");
        if (m->modified_ok) {
            wt_json_uint64(&w, m->modified_bytes);
        } else {
            wt_json_null(&w);
        }
        wt_json_key(&w, "compression_bytes");
        if (m->compression_ok) {
            wt_json_uint64(&w, m->compression_bytes);
        } else {
            wt_json_null(&w);
        }
    }
    wt_json_end_object(&w);
    wt_json_key(&w, "safety");
    wt_json_begin_object(&w);
    wt_json_key(&w, "read_only");
    wt_json_bool(&w, 1);
    wt_json_key(&w, "never_empty_working_sets");
    wt_json_bool(&w, 1);
    wt_json_end_object(&w);
    wt_json_end_object(&w);
    wt_json_finish(&w);
}

void wt_print_maintenance_json(const WT_MaintenanceReport *report, FILE *out)
{
    WT_JsonWriter w;
    size_t i;

    wt_json_init(&w, out);
    wt_json_begin_object(&w);
    wt_json_emit_envelope_head(&w, "maintenance");
    wt_json_key(&w, "maintenance");
    wt_json_begin_object(&w);
    wt_json_key(&w, "scan_ok");
    wt_json_bool(&w, report != NULL && report->scan_ok);
    wt_json_key(&w, "sample_count");
    wt_json_uint64(&w, report != NULL ? report->sample_count : 0ull);
    wt_json_key(&w, "cpu_percent");
    wt_json_double(&w, report != NULL ? report->cpu_percent : 0.0);
    wt_json_key(&w, "disk_active_percent");
    wt_json_double(&w, report != NULL ? report->disk_active_percent : 0.0);
    wt_json_key(&w, "cpu_hot");
    wt_json_bool(&w, report != NULL && report->cpu_hot);
    wt_json_key(&w, "disk_hot");
    wt_json_bool(&w, report != NULL && report->disk_hot);
    wt_json_key(&w, "defender_active");
    wt_json_bool(&w, report != NULL && report->defender_active);
    wt_json_key(&w, "update_active");
    wt_json_bool(&w, report != NULL && report->update_active);
    wt_json_key(&w, "optimize_active");
    wt_json_bool(&w, report != NULL && report->optimize_active);
    wt_json_key(&w, "overlap");
    wt_json_bool(&w, report != NULL && report->overlap);
    wt_json_key(&w, "hits");
    wt_json_begin_array(&w);
    if (report != NULL) {
        for (i = 0; i < report->hit_count; ++i) {
            const WT_MaintHit *h = &report->hits[i];
            wt_json_begin_object(&w);
            wt_json_key(&w, "kind");
            wt_json_string(&w, wt_maint_kind_name(h->kind));
            wt_json_key(&w, "source");
            wt_json_wstring(&w, h->source);
            wt_json_key(&w, "name");
            wt_json_wstring(&w, h->name);
            wt_json_key(&w, "cpu_percent");
            if (h->cpu_percent >= 0.0) {
                wt_json_double(&w, h->cpu_percent);
            } else {
                wt_json_null(&w);
            }
            wt_json_key(&w, "disk_bytes_per_sec");
            if (h->disk_bytes_per_sec >= 0.0) {
                wt_json_double(&w, h->disk_bytes_per_sec);
            } else {
                wt_json_null(&w);
            }
            wt_json_key(&w, "task_running");
            wt_json_bool(&w, h->task_running);
            wt_json_key(&w, "last_run_recent");
            wt_json_bool(&w, h->last_run_recent);
            if (h->last_run_utc[0] != '\0') {
                wt_json_key(&w, "last_run_utc");
                wt_json_string(&w, h->last_run_utc);
            }
            wt_json_end_object(&w);
        }
    }
    wt_json_end_array(&w);
    if (report != NULL && report->note[0] != L'\0') {
        wt_json_key(&w, "note");
        wt_json_wstring(&w, report->note);
    }
    wt_json_end_object(&w);
    wt_json_key(&w, "safety");
    wt_json_begin_object(&w);
    wt_json_key(&w, "read_only");
    wt_json_bool(&w, 1);
    wt_json_key(&w, "never_disable_defender");
    wt_json_bool(&w, 1);
    wt_json_key(&w, "never_disable_windows_update");
    wt_json_bool(&w, 1);
    wt_json_end_object(&w);
    wt_json_end_object(&w);
    wt_json_finish(&w);
}

static void wt_json_emit_process_list(WT_JsonWriter *w,
                                      const WT_ProcessInfo *items,
                                      size_t count,
                                      const WT_ProcessPageInfo *page,
                                      const WT_ShortLivedProcess *short_lived,
                                      size_t short_lived_count)
{
    wt_json_begin_object(w);
    wt_json_emit_envelope_head(w, "processes");
    if (page != NULL) {
        wt_json_key(w, "page");
        wt_json_uint64(w, (unsigned long long)page->page);
        wt_json_key(w, "page_size");
        wt_json_uint64(w, (unsigned long long)page->page_size);
        wt_json_key(w, "page_count");
        wt_json_uint64(w, (unsigned long long)page->page_count);
        wt_json_key(w, "total");
        wt_json_uint64(w, (unsigned long long)page->total);
        wt_json_key(w, "truncated");
        wt_json_bool(w, page->truncated);
    }
    wt_json_key(w, "processes");
    wt_json_begin_array(w);
    for (size_t i = 0; i < count; ++i) {
        wt_json_emit_process(w, &items[i]);
    }
    wt_json_end_array(w);
    if (short_lived != NULL) {
        size_t i;
        wt_json_key(w, "short_lived");
        wt_json_begin_array(w);
        for (i = 0; i < short_lived_count; ++i) {
            wt_json_begin_object(w);
            wt_json_key(w, "pid");
            wt_json_uint64(w, short_lived[i].pid);
            wt_json_key(w, "parent_pid");
            wt_json_uint64(w, short_lived[i].parent_pid);
            wt_json_key(w, "name");
            if (short_lived[i].name[0] != L'\0') {
                wt_json_wstring(w, short_lived[i].name);
            } else {
                wt_json_null(w);
            }
            wt_json_key(w, "exited");
            wt_json_bool(w, short_lived[i].exited);
            wt_json_end_object(w);
        }
        wt_json_end_array(w);
    }
    wt_json_end_object(w);
}

void wt_print_processes_json(const WT_ProcessInfo *items, size_t count,
                             const WT_ShortLivedProcess *short_lived,
                             size_t short_lived_count, FILE *out)
{
    WT_JsonWriter w;
    wt_json_init(&w, out);
    wt_json_emit_process_list(&w, items, count, NULL, short_lived,
                              short_lived_count);
    wt_json_finish(&w);
}

void wt_print_processes_page_json(const WT_ProcessInfo *items, size_t count,
                                  const WT_ProcessPageInfo *page, FILE *out)
{
    WT_JsonWriter w;
    wt_json_init(&w, out);
    wt_json_emit_process_list(&w, items, count, page, NULL, 0);
    wt_json_finish(&w);
}
