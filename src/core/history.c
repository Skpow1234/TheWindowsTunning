#include "core/history.h"

#include "output/json.h"
#include "platform/paths.h"
#include "platform/time.h"

#include <strsafe.h>
#include <stdlib.h>
#include <string.h>

#define WT_RETENTION_HISTORY_DAYS_DEFAULT 30u
#define WT_RETENTION_ROLLBACK_DAYS_DEFAULT 90u

WT_Result wt_paths_baseline_file(wchar_t *out, size_t count)
{
    wchar_t base[MAX_PATH];
    WT_Result r;
    if (out == NULL || count == 0) {
        return WT_ERR_INVALID_ARGUMENT;
    }
    r = wt_paths_user_data_dir(base, ARRAYSIZE(base));
    if (r != WT_OK) {
        return r;
    }
    if (FAILED(StringCchPrintfW(out, count, L"%s\\baseline.json", base))) {
        return WT_ERR_BUFFER_TOO_SMALL;
    }
    return WT_OK;
}

WT_Result wt_paths_settings_file(wchar_t *out, size_t count)
{
    wchar_t base[MAX_PATH];
    WT_Result r;
    if (out == NULL || count == 0) {
        return WT_ERR_INVALID_ARGUMENT;
    }
    r = wt_paths_user_data_dir(base, ARRAYSIZE(base));
    if (r != WT_OK) {
        return r;
    }
    if (FAILED(StringCchPrintfW(out, count, L"%s\\settings.json", base))) {
        return WT_ERR_BUFFER_TOO_SMALL;
    }
    return WT_OK;
}

static char *wt_history_read_file(const wchar_t *path)
{
    FILE *f = NULL;
    long size;
    char *buf;
    size_t got;
    if (path == NULL || _wfopen_s(&f, path, L"rb") != 0 || f == NULL) {
        return NULL;
    }
    if (fseek(f, 0, SEEK_END) != 0) {
        fclose(f);
        return NULL;
    }
    size = ftell(f);
    if (size < 0 || size > (8 << 20)) {
        fclose(f);
        return NULL;
    }
    if (fseek(f, 0, SEEK_SET) != 0) {
        fclose(f);
        return NULL;
    }
    buf = (char *)malloc((size_t)size + 1);
    if (buf == NULL) {
        fclose(f);
        return NULL;
    }
    got = fread(buf, 1, (size_t)size, f);
    buf[got] = '\0';
    fclose(f);
    return buf;
}

static int wt_history_json_get_string(const char *buf, const char *key,
                                      char *out, size_t cap)
{
    char pat[96];
    const char *p;
    size_t i;
    if (cap == 0 || buf == NULL || key == NULL) {
        return 0;
    }
    out[0] = '\0';
    if (FAILED(StringCchPrintfA(pat, sizeof(pat), "\"%s\"", key))) {
        return 0;
    }
    p = strstr(buf, pat);
    if (p == NULL) {
        return 0;
    }
    p += strlen(pat);
    while (*p == ' ' || *p == '\t' || *p == ':' || *p == '\n' || *p == '\r') {
        ++p;
    }
    if (*p == '"') {
        ++p;
        i = 0;
        while (*p != '\0' && *p != '"') {
            if (*p == '\\' && p[1] != '\0') {
                ++p;
            }
            if (i + 1 < cap) {
                out[i++] = *p;
            }
            ++p;
        }
        out[i] = '\0';
        return 1;
    }
    /* number */
    i = 0;
    while ((*p >= '0' && *p <= '9') || *p == '.' || *p == '-' || *p == '+') {
        if (i + 1 < cap) {
            out[i++] = *p;
        }
        ++p;
    }
    out[i] = '\0';
    return i > 0;
}

static double wt_history_json_get_double(const char *buf, const char *key,
                                         int *ok)
{
    char tmp[64];
    if (ok) {
        *ok = 0;
    }
    if (!wt_history_json_get_string(buf, key, tmp, sizeof(tmp)) || tmp[0] == '\0') {
        return 0.0;
    }
    if (ok) {
        *ok = 1;
    }
    return atof(tmp);
}

static int wt_history_name_is_scan(const wchar_t *name)
{
    size_t n;
    if (name == NULL) {
        return 0;
    }
    n = wcslen(name);
    if (n < 6) {
        return 0;
    }
    return _wcsicmp(name + n - 5, L".json") == 0;
}

typedef struct WT_HistoryFileRef {
    wchar_t name[64];
    wchar_t path[MAX_PATH];
} WT_HistoryFileRef;

static int wt_history_collect_sorted(WT_HistoryFileRef *files, size_t cap,
                                     size_t *out_count)
{
    wchar_t dir[MAX_PATH];
    wchar_t pattern[MAX_PATH];
    WIN32_FIND_DATAW fd;
    HANDLE h;
    size_t n = 0;

    *out_count = 0;
    if (wt_paths_history_dir(dir, ARRAYSIZE(dir)) != WT_OK) {
        return 0;
    }
    if (FAILED(StringCchPrintfW(pattern, ARRAYSIZE(pattern), L"%s\\*.json",
                                dir))) {
        return 0;
    }
    h = FindFirstFileW(pattern, &fd);
    if (h == INVALID_HANDLE_VALUE) {
        return 1;
    }
    do {
        size_t i;
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
            continue;
        }
        if (!wt_history_name_is_scan(fd.cFileName)) {
            continue;
        }
        if (n >= cap) {
            break;
        }
        StringCchCopyW(files[n].name, ARRAYSIZE(files[n].name), fd.cFileName);
        StringCchPrintfW(files[n].path, ARRAYSIZE(files[n].path), L"%s\\%s",
                         dir, fd.cFileName);
        /* Insert sorted descending by name (time-based). */
        i = n;
        while (i > 0 && _wcsicmp(files[i].name, files[i - 1].name) > 0) {
            WT_HistoryFileRef tmp = files[i];
            files[i] = files[i - 1];
            files[i - 1] = tmp;
            --i;
        }
        n++;
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    *out_count = n;
    return 1;
}

static void wt_history_prune(unsigned keep_count)
{
    WT_HistoryFileRef files[WT_HISTORY_KEEP_MAX];
    size_t n = 0;
    size_t i;
    if (keep_count == 0) {
        keep_count = WT_HISTORY_KEEP_DEFAULT;
    }
    if (keep_count > WT_HISTORY_KEEP_MAX) {
        keep_count = WT_HISTORY_KEEP_MAX;
    }
    if (!wt_history_collect_sorted(files, ARRAYSIZE(files), &n)) {
        return;
    }
    for (i = keep_count; i < n; ++i) {
        DeleteFileW(files[i].path);
    }
}

WT_Result wt_history_save_scan(const WT_ScanReport *report,
                               const WT_RecommendationList *recs,
                               unsigned keep_count)
{
    wchar_t dir[MAX_PATH];
    wchar_t path[MAX_PATH];
    SYSTEMTIME ut;
    FILE *f = NULL;
    WT_Result r;

    if (report == NULL) {
        return WT_ERR_INVALID_ARGUMENT;
    }
    r = wt_paths_history_dir(dir, ARRAYSIZE(dir));
    if (r != WT_OK) {
        return r;
    }
    r = wt_paths_ensure_dir(dir);
    if (r != WT_OK) {
        return r;
    }
    GetSystemTime(&ut);
    if (FAILED(StringCchPrintfW(path, ARRAYSIZE(path),
                                L"%s\\%04u%02u%02u-%02u%02u%02u-%03u.json", dir,
                                ut.wYear, ut.wMonth, ut.wDay, ut.wHour,
                                ut.wMinute, ut.wSecond, ut.wMilliseconds))) {
        return WT_ERR_BUFFER_TOO_SMALL;
    }
    if (_wfopen_s(&f, path, L"wb") != 0 || f == NULL) {
        return WT_ERR_WIN32;
    }
    wt_print_scan_report_json(report, recs, f);
    fclose(f);
    wt_history_prune(keep_count);
    return WT_OK;
}

WT_Result wt_history_latest_path(wchar_t *out, size_t count)
{
    WT_HistoryFileRef files[WT_HISTORY_MAX_LIST];
    size_t n = 0;
    if (out == NULL || count == 0) {
        return WT_ERR_INVALID_ARGUMENT;
    }
    if (!wt_history_collect_sorted(files, ARRAYSIZE(files), &n) || n == 0) {
        return WT_ERR_NOT_FOUND;
    }
    return FAILED(StringCchCopyW(out, count, files[0].path))
               ? WT_ERR_BUFFER_TOO_SMALL
               : WT_OK;
}

WT_Result wt_history_previous_path(wchar_t *out, size_t count)
{
    WT_HistoryFileRef files[WT_HISTORY_MAX_LIST];
    size_t n = 0;
    if (out == NULL || count == 0) {
        return WT_ERR_INVALID_ARGUMENT;
    }
    if (!wt_history_collect_sorted(files, ARRAYSIZE(files), &n) || n < 2) {
        return WT_ERR_NOT_FOUND;
    }
    return FAILED(StringCchCopyW(out, count, files[1].path))
               ? WT_ERR_BUFFER_TOO_SMALL
               : WT_OK;
}

WT_Result wt_history_list(WT_HistoryListItem *items, size_t cap, size_t *out_count)
{
    WT_HistoryFileRef files[WT_HISTORY_MAX_LIST];
    size_t n = 0;
    size_t i;
    if (out_count == NULL) {
        return WT_ERR_INVALID_ARGUMENT;
    }
    *out_count = 0;
    if (!wt_history_collect_sorted(files, ARRAYSIZE(files), &n)) {
        return WT_ERR_WIN32;
    }
    if (items == NULL || cap == 0) {
        *out_count = n;
        return WT_OK;
    }
    if (n > cap) {
        n = cap;
    }
    for (i = 0; i < n; ++i) {
        StringCchCopyW(items[i].name, ARRAYSIZE(items[i].name), files[i].name);
        StringCchCopyW(items[i].path, ARRAYSIZE(items[i].path), files[i].path);
        items[i].stamp[0] = '\0';
    }
    *out_count = n;
    return WT_OK;
}

WT_Result wt_history_list_print(FILE *out, int json)
{
    WT_HistoryListItem items[WT_HISTORY_MAX_LIST];
    size_t n = 0;
    size_t i;
    WT_Result r = wt_history_list(items, ARRAYSIZE(items), &n);
    if (r != WT_OK) {
        return r;
    }
    if (json) {
        fputs("{\"command\":\"history list\",\"items\":[", out);
        for (i = 0; i < n; ++i) {
            if (i) {
                fputc(',', out);
            }
            fprintf(out, "{\"name\":\"");
            /* names are ASCII timestamps */
            fwprintf(out, L"%ls", items[i].name);
            fputs("\"}", out);
        }
        fputs("]}\n", out);
    } else {
        fputs("Scan history\n\n", out);
        if (n == 0) {
            fputs("  (none — run wintune scan)\n", out);
        } else {
            for (i = 0; i < n; ++i) {
                wprintf(L"  %ls\n", items[i].name);
            }
        }
        fputs("\nStored under %LOCALAPPDATA%\\WinTune\\history\n", out);
    }
    return WT_OK;
}

static WT_Result wt_history_copy_file(const wchar_t *src, const wchar_t *dst)
{
    if (src == NULL || dst == NULL) {
        return WT_ERR_INVALID_ARGUMENT;
    }
    if (!CopyFileW(src, dst, FALSE)) {
        return WT_ERR_WIN32;
    }
    return WT_OK;
}

WT_Result wt_baseline_save_from_latest(void)
{
    wchar_t latest[MAX_PATH];
    wchar_t base[MAX_PATH];
    wchar_t dir[MAX_PATH];
    WT_Result r;
    r = wt_history_latest_path(latest, ARRAYSIZE(latest));
    if (r != WT_OK) {
        return r;
    }
    r = wt_paths_user_data_dir(dir, ARRAYSIZE(dir));
    if (r != WT_OK) {
        return r;
    }
    r = wt_paths_ensure_dir(dir);
    if (r != WT_OK) {
        return r;
    }
    r = wt_paths_baseline_file(base, ARRAYSIZE(base));
    if (r != WT_OK) {
        return r;
    }
    return wt_history_copy_file(latest, base);
}

WT_Result wt_baseline_save_scan(const WT_ScanReport *report,
                                const WT_RecommendationList *recs)
{
    wchar_t path[MAX_PATH];
    wchar_t dir[MAX_PATH];
    FILE *f = NULL;
    WT_Result r;
    if (report == NULL) {
        return WT_ERR_INVALID_ARGUMENT;
    }
    r = wt_paths_user_data_dir(dir, ARRAYSIZE(dir));
    if (r != WT_OK) {
        return r;
    }
    r = wt_paths_ensure_dir(dir);
    if (r != WT_OK) {
        return r;
    }
    r = wt_paths_baseline_file(path, ARRAYSIZE(path));
    if (r != WT_OK) {
        return r;
    }
    if (_wfopen_s(&f, path, L"wb") != 0 || f == NULL) {
        return WT_ERR_WIN32;
    }
    wt_print_scan_report_json(report, recs, f);
    fclose(f);
    return WT_OK;
}

static void wt_history_collect_rec_ids(const char *buf, char ids[][64],
                                       size_t cap, size_t *out_n)
{
    const char *p = buf;
    size_t n = 0;
    *out_n = 0;
    if (buf == NULL) {
        return;
    }
    while (n < cap) {
        const char *idk = strstr(p, "\"id\"");
        char id[64];
        if (idk == NULL) {
            break;
        }
        if (!wt_history_json_get_string(idk, "id", id, sizeof(id)) ||
            id[0] == '\0' || strncmp(id, "WT-", 3) != 0) {
            p = idk + 4;
            continue;
        }
        StringCchCopyA(ids[n], 64, id);
        n++;
        p = idk + 4;
    }
    *out_n = n;
}

static void wt_history_print_metric_delta(FILE *out, const char *label,
                                          double a, int a_ok, double b, int b_ok,
                                          int json, int *first)
{
    if (!a_ok || !b_ok) {
        return;
    }
    if (json) {
        if (!*first) {
            fputc(',', out);
        }
        *first = 0;
        fprintf(out,
                "{\"metric\":\"%s\",\"a\":%.2f,\"b\":%.2f,\"delta\":%.2f}",
                label, a, b, b - a);
    } else {
        fprintf(out, "  %-12s  %.1f → %.1f  (%+.1f)\n", label, a, b, b - a);
    }
}

static WT_Result wt_history_diff_buffers(const char *a, const char *b, FILE *out,
                                         int json, const char *title)
{
    int a_ok = 0, b_ok = 0;
    double a_cpu, b_cpu, a_mem, b_mem, a_disk, b_disk;
    char ids_a[128][64];
    char ids_b[128][64];
    size_t na = 0, nb = 0, i, j;
    int first = 1;

    if (a == NULL || b == NULL || out == NULL) {
        return WT_ERR_INVALID_ARGUMENT;
    }
    a_cpu = wt_history_json_get_double(a, "total_usage_percent", &a_ok);
    b_cpu = wt_history_json_get_double(b, "total_usage_percent", &b_ok);
    /* Prefer first total_usage; memory used_percent may collide — search after
     * memory object when possible. Good enough for smoke diffs. */
    a_mem = wt_history_json_get_double(a, "used_percent", &a_ok);
    {
        int ok2 = 0;
        b_mem = wt_history_json_get_double(b, "used_percent", &ok2);
        if (!ok2) {
            a_ok = 0;
        }
    }
    a_disk = wt_history_json_get_double(a, "disk_active_percent", &a_ok);
    b_disk = wt_history_json_get_double(b, "disk_active_percent", &b_ok);

    /* Re-read with dedicated ok flags */
    {
        int ca = 0, cb = 0, ma = 0, mb = 0, da = 0, db = 0;
        a_cpu = wt_history_json_get_double(a, "total_usage_percent", &ca);
        b_cpu = wt_history_json_get_double(b, "total_usage_percent", &cb);
        a_mem = wt_history_json_get_double(a, "used_percent", &ma);
        b_mem = wt_history_json_get_double(b, "used_percent", &mb);
        a_disk = wt_history_json_get_double(a, "disk_active_percent", &da);
        b_disk = wt_history_json_get_double(b, "disk_active_percent", &db);

        if (json) {
            fprintf(out, "{\"command\":\"diff\",\"title\":\"%s\",\"metrics\":[",
                    title != NULL ? title : "diff");
            first = 1;
            wt_history_print_metric_delta(out, "cpu_percent", a_cpu, ca, b_cpu,
                                          cb, 1, &first);
            wt_history_print_metric_delta(out, "memory_percent", a_mem, ma, b_mem,
                                          mb, 1, &first);
            wt_history_print_metric_delta(out, "disk_active_percent", a_disk, da,
                                          b_disk, db, 1, &first);
            fputs("],\"new_recommendation_ids\":[", out);
        } else {
            fprintf(out, "%s\n\n", title != NULL ? title : "Report diff");
            fputs("Metrics (A → B):\n", out);
            first = 1;
            wt_history_print_metric_delta(out, "CPU %", a_cpu, ca, b_cpu, cb, 0,
                                          &first);
            wt_history_print_metric_delta(out, "Memory %", a_mem, ma, b_mem, mb,
                                          0, &first);
            wt_history_print_metric_delta(out, "Disk %", a_disk, da, b_disk, db,
                                          0, &first);
            fputs("\nNew recommendation ids in B:\n", out);
        }
    }

    wt_history_collect_rec_ids(a, ids_a, 128, &na);
    wt_history_collect_rec_ids(b, ids_b, 128, &nb);
    first = 1;
    {
        int any = 0;
        for (i = 0; i < nb; ++i) {
            int found = 0;
            for (j = 0; j < na; ++j) {
                if (_stricmp(ids_b[i], ids_a[j]) == 0) {
                    found = 1;
                    break;
                }
            }
            if (!found) {
                any = 1;
                if (json) {
                    if (!first) {
                        fputc(',', out);
                    }
                    first = 0;
                    fprintf(out, "\"%s\"", ids_b[i]);
                } else {
                    fprintf(out, "  %s\n", ids_b[i]);
                }
            }
        }
        if (!json && !any) {
            fputs("  (none)\n", out);
        }
    }
    if (json) {
        fputs("]}\n", out);
    }
    return WT_OK;
}

WT_Result wt_report_diff_files(const wchar_t *path_a, const wchar_t *path_b,
                               FILE *out, int json)
{
    char *a;
    char *b;
    WT_Result r;
    if (path_a == NULL || path_b == NULL || out == NULL) {
        return WT_ERR_INVALID_ARGUMENT;
    }
    a = wt_history_read_file(path_a);
    b = wt_history_read_file(path_b);
    if (a == NULL || b == NULL) {
        free(a);
        free(b);
        return WT_ERR_NOT_FOUND;
    }
    r = wt_history_diff_buffers(a, b, out, json, "Report diff");
    free(a);
    free(b);
    return r;
}

WT_Result wt_baseline_diff_print(FILE *out, int json)
{
    wchar_t baseline[MAX_PATH];
    wchar_t latest[MAX_PATH];
    char *a;
    char *b;
    WT_Result r;
    r = wt_paths_baseline_file(baseline, ARRAYSIZE(baseline));
    if (r != WT_OK) {
        return r;
    }
    r = wt_history_latest_path(latest, ARRAYSIZE(latest));
    if (r != WT_OK) {
        return r;
    }
    a = wt_history_read_file(baseline);
    b = wt_history_read_file(latest);
    if (a == NULL) {
        free(b);
        return WT_ERR_NOT_FOUND;
    }
    if (b == NULL) {
        free(a);
        return WT_ERR_NOT_FOUND;
    }
    r = wt_history_diff_buffers(a, b, out, json, "Baseline diff (baseline → latest)");
    free(a);
    free(b);
    return r;
}

WT_Result wt_history_print_new_findings(FILE *out, int json,
                                        const WT_RecommendationList *current)
{
    wchar_t prev[MAX_PATH];
    char *buf;
    char ids_prev[128][64];
    size_t np = 0;
    size_t i, j;
    int first = 1;
    int any = 0;
    WT_Result r;

    if (out == NULL || current == NULL) {
        return WT_ERR_INVALID_ARGUMENT;
    }
    r = wt_history_previous_path(prev, ARRAYSIZE(prev));
    if (r == WT_ERR_NOT_FOUND) {
        /* Fall back: compare against latest if we just saved current as latest —
         * caller should pass previous. If only one history file, nothing new. */
        if (json) {
            fputs("{\"command\":\"new_findings\",\"items\":[]}\n", out);
        } else {
            fputs("New findings: (no previous scan in history)\n", out);
        }
        return WT_OK;
    }
    if (r != WT_OK) {
        return r;
    }
    buf = wt_history_read_file(prev);
    if (buf == NULL) {
        return WT_ERR_WIN32;
    }
    wt_history_collect_rec_ids(buf, ids_prev, 128, &np);
    free(buf);

    if (json) {
        fputs("{\"command\":\"new_findings\",\"items\":[", out);
    } else {
        fputs("New findings since previous scan:\n", out);
    }
    for (i = 0; i < current->count; ++i) {
        int found = 0;
        for (j = 0; j < np; ++j) {
            if (_stricmp(current->items[i].id, ids_prev[j]) == 0) {
                found = 1;
                break;
            }
        }
        if (!found) {
            any = 1;
            if (json) {
                if (!first) {
                    fputc(',', out);
                }
                first = 0;
                fprintf(out, "{\"id\":\"%s\",\"title\":\"%s\"}",
                        current->items[i].id, current->items[i].title);
            } else {
                fprintf(out, "  %s  %s\n", current->items[i].id,
                        current->items[i].title);
            }
        }
    }
    if (json) {
        fputs("]}\n", out);
    } else if (!any) {
        fputs("  (none)\n", out);
    }
    return WT_OK;
}

void wt_boot_history_print_chart(FILE *out, const WT_BootHistory *hist)
{
    unsigned long max_ms = 1;
    size_t i;
    if (out == NULL || hist == NULL || hist->count == 0) {
        return;
    }
    for (i = 0; i < hist->count; ++i) {
        if (hist->entries[i].boot_duration_ms > max_ms) {
            max_ms = hist->entries[i].boot_duration_ms;
        }
    }
    fputs("\nBoot duration chart (recent → older):\n", out);
    for (i = 0; i < hist->count; ++i) {
        const WT_BootHistoryEntry *e = &hist->entries[i];
        int bars = (int)((e->boot_duration_ms * 40ull) / max_ms);
        int b;
        if (bars < 1 && e->boot_duration_ms > 0) {
            bars = 1;
        }
        if (bars > 40) {
            bars = 40;
        }
        fprintf(out, "  %c %5.1fs |", e->kind == WT_BOOT_KIND_COLD     ? 'C'
                                     : e->kind == WT_BOOT_KIND_WARM ? 'W'
                                                                   : '?',
                e->boot_duration_ms / 1000.0);
        for (b = 0; b < bars; ++b) {
            fputc('#', out);
        }
        fputc('\n', out);
    }
    fputs("  C=cold  W=warm/hybrid\n", out);
}

static int wt_retention_file_older_than(const wchar_t *path, unsigned days)
{
    HANDLE h;
    FILETIME ft;
    ULARGE_INTEGER file_uli, now_uli;
    ULONGLONG age_100ns;
    ULONGLONG limit;
    h = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING,
                    FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) {
        return 0;
    }
    if (!GetFileTime(h, NULL, NULL, &ft)) {
        CloseHandle(h);
        return 0;
    }
    CloseHandle(h);
    file_uli.LowPart = ft.dwLowDateTime;
    file_uli.HighPart = ft.dwHighDateTime;
    GetSystemTimeAsFileTime(&ft);
    now_uli.LowPart = ft.dwLowDateTime;
    now_uli.HighPart = ft.dwHighDateTime;
    if (now_uli.QuadPart <= file_uli.QuadPart) {
        return 0;
    }
    age_100ns = now_uli.QuadPart - file_uli.QuadPart;
    limit = (ULONGLONG)days * 24ull * 60ull * 60ull * 10000000ull;
    return age_100ns > limit;
}

static size_t wt_retention_prune_dir(const wchar_t *dir, const wchar_t *glob,
                                     unsigned days)
{
    wchar_t pattern[MAX_PATH];
    WIN32_FIND_DATAW fd;
    HANDLE h;
    size_t removed = 0;
    if (FAILED(StringCchPrintfW(pattern, ARRAYSIZE(pattern), L"%s\\%s", dir,
                                glob))) {
        return 0;
    }
    h = FindFirstFileW(pattern, &fd);
    if (h == INVALID_HANDLE_VALUE) {
        return 0;
    }
    do {
        wchar_t path[MAX_PATH];
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
            continue;
        }
        if (FAILED(StringCchPrintfW(path, ARRAYSIZE(path), L"%s\\%s", dir,
                                    fd.cFileName))) {
            continue;
        }
        if (wt_retention_file_older_than(path, days)) {
            if (DeleteFileW(path)) {
                removed++;
            }
        }
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    return removed;
}

WT_Result wt_retention_run(unsigned history_days, unsigned rollback_days,
                           FILE *out, int json)
{
    wchar_t hist_dir[MAX_PATH];
    wchar_t roll_dir[MAX_PATH];
    size_t hist_n = 0;
    size_t roll_n = 0;
    WT_Result r;

    if (history_days == 0) {
        history_days = WT_RETENTION_HISTORY_DAYS_DEFAULT;
    }
    if (rollback_days == 0) {
        rollback_days = WT_RETENTION_ROLLBACK_DAYS_DEFAULT;
    }

    r = wt_paths_history_dir(hist_dir, ARRAYSIZE(hist_dir));
    if (r == WT_OK) {
        (void)wt_paths_ensure_dir(hist_dir);
        hist_n = wt_retention_prune_dir(hist_dir, L"*.json", history_days);
    }
    r = wt_paths_rollback_dir(roll_dir, ARRAYSIZE(roll_dir));
    if (r == WT_OK) {
        (void)wt_paths_ensure_dir(roll_dir);
        roll_n = wt_retention_prune_dir(roll_dir, L"*.json", rollback_days);
    }

    if (out == NULL) {
        return WT_OK;
    }
    if (json) {
        fprintf(out,
                "{\"command\":\"retention\",\"history_days\":%u,"
                "\"rollback_days\":%u,\"history_removed\":%zu,"
                "\"rollback_removed\":%zu}\n",
                history_days, rollback_days, hist_n, roll_n);
    } else {
        fprintf(out,
                "Retention complete\n"
                "  History older than %u days removed: %zu\n"
                "  Rollback older than %u days removed: %zu\n",
                history_days, hist_n, rollback_days, roll_n);
    }
    return WT_OK;
}

void wt_history_print_trend_line(FILE *out, const WT_ScanReport *report)
{
    wchar_t prev[MAX_PATH];
    char *buf;
    int ca = 0, ma = 0, da = 0;
    double p_cpu, p_mem, p_disk;
    double c_cpu = 0.0, c_mem = 0.0, c_disk = 0.0;

    if (out == NULL || report == NULL) {
        return;
    }
    /* Prefer previous (not latest): caller may have just saved the current
     * scan as the newest history file. */
    if (wt_history_previous_path(prev, ARRAYSIZE(prev)) != WT_OK) {
        return;
    }
    buf = wt_history_read_file(prev);
    if (buf == NULL) {
        return;
    }
    p_cpu = wt_history_json_get_double(buf, "total_usage_percent", &ca);
    p_mem = wt_history_json_get_double(buf, "used_percent", &ma);
    p_disk = wt_history_json_get_double(buf, "disk_active_percent", &da);
    free(buf);

    if (report->cpu_ok && report->cpu.available) {
        c_cpu = report->cpu.total_usage_percent;
    } else {
        ca = 0;
    }
    if (report->memory_ok) {
        c_mem = report->memory.used_percent;
    } else {
        ma = 0;
    }
    if (report->disk_active_ok) {
        c_disk = report->disk_active_percent;
    } else {
        da = 0;
    }
    if (!ca && !ma && !da) {
        return;
    }
    fputs("Trend vs previous scan:", out);
    if (ca) {
        fprintf(out, " CPU %+.1f%%", c_cpu - p_cpu);
    }
    if (ma) {
        fprintf(out, "  Mem %+.1f%%", c_mem - p_mem);
    }
    if (da) {
        fprintf(out, "  Disk %+.1f%%", c_disk - p_disk);
    }
    fputc('\n', out);
}

WT_Result wt_settings_load_defaults(WT_CliDefaults *out)
{
    wchar_t path[MAX_PATH];
    char *buf;
    char theme[64];
    int ok = 0;
    double samples;
    double interval;
    WT_Result r;

    if (out == NULL) {
        return WT_ERR_INVALID_ARGUMENT;
    }
    ZeroMemory(out, sizeof(*out));
    r = wt_paths_settings_file(path, ARRAYSIZE(path));
    if (r != WT_OK) {
        return r;
    }
    buf = wt_history_read_file(path);
    if (buf == NULL) {
        return WT_ERR_NOT_FOUND;
    }

    if (wt_history_json_get_string(buf, "theme", theme, sizeof(theme)) &&
        theme[0] != '\0') {
        if (MultiByteToWideChar(CP_UTF8, 0, theme, -1, out->theme,
                                (int)ARRAYSIZE(out->theme)) > 0) {
            out->has_theme = 1;
        }
    }
    samples = wt_history_json_get_double(buf, "samples", &ok);
    if (ok && samples >= 1.0 && samples <= 1000.0) {
        out->has_samples = 1;
        out->samples = (long)samples;
    }
    interval = wt_history_json_get_double(buf, "interval_ms", &ok);
    if (ok && interval >= 50.0 && interval <= 600000.0) {
        out->has_interval_ms = 1;
        out->interval_ms = (long)interval;
    }
    free(buf);
    if (!out->has_theme && !out->has_samples && !out->has_interval_ms) {
        return WT_ERR_NOT_FOUND;
    }
    return WT_OK;
}

WT_Result wt_settings_save_theme(const wchar_t *theme_name)
{
    wchar_t path[MAX_PATH];
    wchar_t dir[MAX_PATH];
    FILE *f = NULL;
    char utf8[64];
    WT_CliDefaults cur;
    WT_Result r;
    if (theme_name == NULL || theme_name[0] == L'\0') {
        return WT_ERR_INVALID_ARGUMENT;
    }
    r = wt_paths_user_data_dir(dir, ARRAYSIZE(dir));
    if (r != WT_OK) {
        return r;
    }
    r = wt_paths_ensure_dir(dir);
    if (r != WT_OK) {
        return r;
    }
    r = wt_paths_settings_file(path, ARRAYSIZE(path));
    if (r != WT_OK) {
        return r;
    }
    if (WideCharToMultiByte(CP_UTF8, 0, theme_name, -1, utf8, (int)sizeof(utf8),
                            NULL, NULL) <= 0) {
        return WT_ERR_WIN32;
    }
    /* Preserve samples/interval_ms when rewriting theme (Phase 119). */
    (void)wt_settings_load_defaults(&cur);
    if (_wfopen_s(&f, path, L"wb") != 0 || f == NULL) {
        return WT_ERR_WIN32;
    }
    fputs("{\n", f);
    fprintf(f, "  \"theme\": \"%s\"", utf8);
    if (cur.has_samples) {
        fprintf(f, ",\n  \"samples\": %ld", cur.samples);
    }
    if (cur.has_interval_ms) {
        fprintf(f, ",\n  \"interval_ms\": %ld", cur.interval_ms);
    }
    fputs("\n}\n", f);
    fclose(f);
    return WT_OK;
}

WT_Result wt_settings_load_theme(wchar_t *out, size_t count)
{
    WT_CliDefaults d;
    WT_Result r;
    if (out == NULL || count == 0) {
        return WT_ERR_INVALID_ARGUMENT;
    }
    out[0] = L'\0';
    r = wt_settings_load_defaults(&d);
    if (r != WT_OK || !d.has_theme) {
        return (r == WT_OK) ? WT_ERR_NOT_FOUND : r;
    }
    return FAILED(StringCchCopyW(out, count, d.theme)) ? WT_ERR_BUFFER_TOO_SMALL
                                                       : WT_OK;
}
