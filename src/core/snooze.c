#include "core/snooze.h"
#include "platform/paths.h"

#include <windows.h>
#include <strsafe.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct WT_SnoozeItem {
    char id[64];
    char until_utc[32];
} WT_SnoozeItem;

typedef struct WT_SnoozeStore {
    WT_SnoozeItem items[WT_MAX_SNOOZE_ITEMS];
    size_t count;
} WT_SnoozeStore;

WT_Result wt_paths_snooze_file(wchar_t *out, size_t count)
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
    if (FAILED(StringCchPrintfW(out, count, L"%s\\snooze.json", base))) {
        return WT_ERR_BUFFER_TOO_SMALL;
    }
    return WT_OK;
}

static void wt_snooze_now_utc(char *out, size_t cap)
{
    SYSTEMTIME ut;
    GetSystemTime(&ut);
    StringCchPrintfA(out, cap, "%04u-%02u-%02uT%02u:%02u:%02uZ", ut.wYear,
                     ut.wMonth, ut.wDay, ut.wHour, ut.wMinute, ut.wSecond);
}

static void wt_snooze_until_utc(unsigned days, char *out, size_t cap)
{
    FILETIME ft;
    ULARGE_INTEGER uli;
    SYSTEMTIME st;
    GetSystemTimeAsFileTime(&ft);
    uli.LowPart = ft.dwLowDateTime;
    uli.HighPart = ft.dwHighDateTime;
    /* 100-ns units: days * 24 * 60 * 60 * 10^7 */
    uli.QuadPart += (ULONGLONG)days * 24ull * 60ull * 60ull * 10000000ull;
    ft.dwLowDateTime = uli.LowPart;
    ft.dwHighDateTime = uli.HighPart;
    FileTimeToSystemTime(&ft, &st);
    StringCchPrintfA(out, cap, "%04u-%02u-%02uT%02u:%02u:%02uZ", st.wYear,
                     st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
}

static int wt_snooze_until_active(const char *until_utc)
{
    char now[32];
    if (until_utc == NULL || until_utc[0] == '\0') {
        return 0;
    }
    wt_snooze_now_utc(now, sizeof(now));
    return strcmp(until_utc, now) > 0;
}

static char *wt_snooze_read_file(void)
{
    wchar_t path[MAX_PATH];
    FILE *f = NULL;
    long size;
    char *buf;
    size_t got;

    if (wt_paths_snooze_file(path, ARRAYSIZE(path)) != WT_OK) {
        return NULL;
    }
    if (_wfopen_s(&f, path, L"rb") != 0 || f == NULL) {
        return NULL;
    }
    if (fseek(f, 0, SEEK_END) != 0) {
        fclose(f);
        return NULL;
    }
    size = ftell(f);
    if (size < 0 || size > (1 << 20)) {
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

/* Minimal extract of "key":"value" (same style as rollback). */
static int wt_snooze_json_get(const char *buf, const char *key, char *out,
                              size_t cap)
{
    char pat[96];
    const char *p;
    size_t i;

    if (cap == 0) {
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
    while (*p == ' ' || *p == '\t' || *p == ':') {
        ++p;
    }
    if (*p != '"') {
        return 0;
    }
    ++p;
    i = 0;
    while (*p != '\0' && *p != '"') {
        char c = *p++;
        if (c == '\\' && *p != '\0') {
            ++p;
            continue;
        }
        if (i + 1 < cap) {
            out[i++] = c;
        }
    }
    out[i] = '\0';
    return 1;
}

static void wt_snooze_load(WT_SnoozeStore *store)
{
    char *buf;
    const char *p;

    memset(store, 0, sizeof(*store));
    buf = wt_snooze_read_file();
    if (buf == NULL) {
        return;
    }
    p = buf;
    while (store->count < WT_MAX_SNOOZE_ITEMS) {
        const char *obj = strstr(p, "\"id\"");
        char id[64];
        char until[32];
        const char *end;

        if (obj == NULL) {
            break;
        }
        if (!wt_snooze_json_get(obj, "id", id, sizeof(id)) || id[0] == '\0') {
            p = obj + 4;
            continue;
        }
        until[0] = '\0';
        (void)wt_snooze_json_get(obj, "until_utc", until, sizeof(until));
        StringCchCopyA(store->items[store->count].id,
                       sizeof(store->items[store->count].id), id);
        StringCchCopyA(store->items[store->count].until_utc,
                       sizeof(store->items[store->count].until_utc), until);
        store->count++;
        end = strchr(obj, '}');
        p = (end != NULL) ? end + 1 : obj + 4;
    }
    free(buf);
}

static WT_Result wt_snooze_save(const WT_SnoozeStore *store)
{
    wchar_t path[MAX_PATH];
    wchar_t dir[MAX_PATH];
    FILE *f = NULL;
    WT_Result r;

    r = wt_paths_user_data_dir(dir, ARRAYSIZE(dir));
    if (r != WT_OK) {
        return r;
    }
    r = wt_paths_ensure_dir(dir);
    if (r != WT_OK) {
        return r;
    }
    r = wt_paths_snooze_file(path, ARRAYSIZE(path));
    if (r != WT_OK) {
        return r;
    }
    if (_wfopen_s(&f, path, L"wb") != 0 || f == NULL) {
        return WT_ERR_WIN32;
    }
    fputs("{\n  \"items\": [\n", f);
    for (size_t i = 0; i < store->count; ++i) {
        const WT_SnoozeItem *it = &store->items[i];
        fprintf(f, "    {\"id\": \"%s\", \"until_utc\": \"%s\"}%s\n", it->id,
                it->until_utc, (i + 1 < store->count) ? "," : "");
    }
    fputs("  ]\n}\n", f);
    fclose(f);
    return WT_OK;
}

WT_Result wt_snooze_add(const char *rec_id, unsigned days)
{
    WT_SnoozeStore store;
    size_t i;
    char until[32];

    if (rec_id == NULL || rec_id[0] == '\0') {
        return WT_ERR_INVALID_ARGUMENT;
    }
    if (days == 0) {
        days = WT_SNOOZE_DEFAULT_DAYS;
    }
    if (days > WT_SNOOZE_MAX_DAYS) {
        days = WT_SNOOZE_MAX_DAYS;
    }
    if (strlen(rec_id) >= 64) {
        return WT_ERR_INVALID_ARGUMENT;
    }

    wt_snooze_load(&store);
    wt_snooze_until_utc(days, until, sizeof(until));

    for (i = 0; i < store.count; ++i) {
        if (_stricmp(store.items[i].id, rec_id) == 0) {
            StringCchCopyA(store.items[i].until_utc,
                           sizeof(store.items[i].until_utc), until);
            return wt_snooze_save(&store);
        }
    }
    if (store.count >= WT_MAX_SNOOZE_ITEMS) {
        return WT_ERR_BUFFER_TOO_SMALL;
    }
    StringCchCopyA(store.items[store.count].id,
                   sizeof(store.items[store.count].id), rec_id);
    StringCchCopyA(store.items[store.count].until_utc,
                   sizeof(store.items[store.count].until_utc), until);
    store.count++;
    return wt_snooze_save(&store);
}

WT_Result wt_snooze_clear(const char *rec_id)
{
    WT_SnoozeStore store;
    WT_SnoozeStore keep;
    size_t i;

    wt_snooze_load(&store);
    memset(&keep, 0, sizeof(keep));
    if (rec_id == NULL || rec_id[0] == '\0') {
        return wt_snooze_save(&keep);
    }
    for (i = 0; i < store.count; ++i) {
        if (_stricmp(store.items[i].id, rec_id) == 0) {
            continue;
        }
        keep.items[keep.count++] = store.items[i];
    }
    return wt_snooze_save(&keep);
}

int wt_snooze_is_active(const char *rec_id)
{
    WT_SnoozeStore store;
    size_t i;

    if (rec_id == NULL || rec_id[0] == '\0') {
        return 0;
    }
    wt_snooze_load(&store);
    for (i = 0; i < store.count; ++i) {
        if (_stricmp(store.items[i].id, rec_id) == 0) {
            return wt_snooze_until_active(store.items[i].until_utc);
        }
    }
    return 0;
}

void wt_snooze_filter_recommendations(WT_RecommendationList *list)
{
    WT_SnoozeStore store;
    size_t w = 0;
    size_t i;

    if (list == NULL || list->count == 0) {
        return;
    }
    wt_snooze_load(&store);
    if (store.count == 0) {
        return;
    }
    for (i = 0; i < list->count; ++i) {
        int snoozed = 0;
        for (size_t j = 0; j < store.count; ++j) {
            if (_stricmp(store.items[j].id, list->items[i].id) == 0 &&
                wt_snooze_until_active(store.items[j].until_utc)) {
                snoozed = 1;
                break;
            }
        }
        if (snoozed) {
            continue;
        }
        if (w != i) {
            list->items[w] = list->items[i];
        }
        w++;
    }
    list->count = w;
}

WT_Result wt_snooze_list(FILE *out, int json)
{
    WT_SnoozeStore store;
    size_t active = 0;
    int first = 1;

    if (out == NULL) {
        return WT_ERR_INVALID_ARGUMENT;
    }
    wt_snooze_load(&store);

    if (json) {
        fputs("{\"command\":\"snooze list\",\"items\":[", out);
    } else {
        fputs("Snoozed recommendations\n\n", out);
    }

    for (size_t i = 0; i < store.count; ++i) {
        const WT_SnoozeItem *it = &store.items[i];
        int is_active = wt_snooze_until_active(it->until_utc);
        if (!is_active) {
            continue;
        }
        active++;
        if (json) {
            if (!first) {
                fputc(',', out);
            }
            first = 0;
            fprintf(out, "{\"id\":\"%s\",\"until_utc\":\"%s\"}", it->id,
                    it->until_utc);
        } else {
            fprintf(out, "  %-20s until %s\n", it->id, it->until_utc);
        }
    }

    if (json) {
        fputs("]}\n", out);
    } else if (active == 0) {
        fputs("  (none)\n", out);
        fputs("\nSnooze one with: wintune snooze <ID> [--days N]\n", out);
    } else {
        fputs("\nClear one with: wintune snooze clear <ID>\n", out);
    }
    return WT_OK;
}
