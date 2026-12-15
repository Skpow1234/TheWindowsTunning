#include "fleet/fleet_pack.h"

#include "common/sha256.h"
#include "common/utf8.h"
#include "common/zip_store.h"
#include "output/json.h"
#include "platform/time.h"
#include "platform/paths.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <bcrypt.h>
#include <strsafe.h>

#pragma comment(lib, "bcrypt.lib")

#ifndef NT_SUCCESS
#define NT_SUCCESS(Status) (((NTSTATUS)(Status)) >= 0)
#endif

#ifndef WT_VERSION_STRING
#define WT_VERSION_STRING "0.1.0"
#endif

#define WT_FLEET_PACK_MAX_FILES 512
#define WT_FLEET_PACK_MAX_BYTES (64ull * 1024ull * 1024ull)

typedef struct WT_FleetFile {
    wchar_t full_path[MAX_PATH];
    wchar_t temp_path[MAX_PATH]; /* redacted temp copy when set */
    char zip_name[280]; /* reports/<basename> UTF-8 */
    char base_utf8[260];
    char hostname[128];
    char schema_version[32];
    int schema_major;
    unsigned high_count;
    unsigned long long size;
    unsigned long crc32;
    unsigned char sha256[32];
} WT_FleetFile;

static WT_Result wt_fleet_hash_and_crc_file(WT_FleetFile *f);

static int wt_fleet_json_get_string(const char *buf, const char *key, char *out,
                                    size_t cap)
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
    if (*p != '"') {
        return 0;
    }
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

static int wt_fleet_schema_major(const char *ver)
{
    if (ver == NULL || ver[0] == '\0') {
        return 0;
    }
    if (ver[0] < '0' || ver[0] > '9') {
        return 0;
    }
    return atoi(ver);
}

static unsigned wt_fleet_count_high(const char *json)
{
    unsigned n = 0;
    const char *p = json;
    if (p == NULL) {
        return 0;
    }
    while ((p = strstr(p, "\"severity\"")) != NULL) {
        p += 11;
        while (*p == ' ' || *p == '\t' || *p == ':' || *p == '\n' || *p == '\r') {
            ++p;
        }
        if (strncmp(p, "\"high\"", 6) == 0 ||
            strncmp(p, "\"critical\"", 10) == 0) {
            n++;
        }
    }
    return n;
}

static WT_Result wt_fleet_read_all(const wchar_t *path, char **out, size_t *out_len)
{
    HANDLE h;
    LARGE_INTEGER sz;
    char *buf;
    DWORD n = 0;

    if (path == NULL || out == NULL || out_len == NULL) {
        return WT_ERR_INVALID_ARGUMENT;
    }
    *out = NULL;
    *out_len = 0;
    h = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING,
                    FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) {
        DWORD err = GetLastError();
        if (err == ERROR_ACCESS_DENIED) {
            return WT_ERR_ACCESS_DENIED;
        }
        if (err == ERROR_FILE_NOT_FOUND || err == ERROR_PATH_NOT_FOUND) {
            return WT_ERR_NOT_FOUND;
        }
        return WT_ERR_WIN32;
    }
    if (!GetFileSizeEx(h, &sz) || sz.QuadPart < 0 ||
        (unsigned long long)sz.QuadPart > WT_FLEET_PACK_MAX_BYTES) {
        CloseHandle(h);
        return WT_ERR_NOT_SUPPORTED;
    }
    buf = (char *)malloc((size_t)sz.QuadPart + 1u);
    if (buf == NULL) {
        CloseHandle(h);
        return WT_ERR_OUT_OF_MEMORY;
    }
    if (sz.QuadPart > 0 &&
        (!ReadFile(h, buf, (DWORD)sz.QuadPart, &n, NULL) ||
         n != (DWORD)sz.QuadPart)) {
        free(buf);
        CloseHandle(h);
        return WT_ERR_WIN32;
    }
    buf[sz.QuadPart] = '\0';
    CloseHandle(h);
    *out = buf;
    *out_len = (size_t)sz.QuadPart;
    return WT_OK;
}

/* Replace JSON string values for key with "redacted" (best-effort). */
static void wt_fleet_redact_key(char *json, const char *key)
{
    char pat[96];
    char *p;
    if (json == NULL || key == NULL) {
        return;
    }
    if (FAILED(StringCchPrintfA(pat, sizeof(pat), "\"%s\"", key))) {
        return;
    }
    p = json;
    while ((p = strstr(p, pat)) != NULL) {
        char *q = p + strlen(pat);
        while (*q == ' ' || *q == '\t' || *q == ':' || *q == '\n' || *q == '\r') {
            ++q;
        }
        if (*q == '"') {
            char *end;
            size_t old_len;
            const char *repl = "redacted";
            size_t repl_len = 8;
            ++q;
            end = q;
            while (*end != '\0' && *end != '"') {
                if (*end == '\\' && end[1] != '\0') {
                    end += 2;
                    continue;
                }
                ++end;
            }
            if (*end != '"') {
                break;
            }
            old_len = (size_t)(end - q);
            if (old_len >= repl_len) {
                memcpy(q, repl, repl_len);
                if (old_len > repl_len) {
                    memset(q + repl_len, ' ', old_len - repl_len);
                }
            } else {
                /* Shorter original — leave as-is rather than shift the buffer. */
            }
            p = end + 1;
        } else {
            p = q;
        }
    }
}

static WT_Result wt_fleet_write_temp_redacted(WT_FleetFile *f, const char *json,
                                              size_t len)
{
    wchar_t tmp[MAX_PATH];
    char *copy;
    DWORD n = 0;
    HANDLE h;
    UINT u;

    if (f == NULL || json == NULL) {
        return WT_ERR_INVALID_ARGUMENT;
    }
    copy = (char *)malloc(len + 1u);
    if (copy == NULL) {
        return WT_ERR_OUT_OF_MEMORY;
    }
    memcpy(copy, json, len);
    copy[len] = '\0';
    wt_fleet_redact_key(copy, "hostname");
    wt_fleet_redact_key(copy, "username");
    wt_fleet_redact_key(copy, "user");

    u = GetTempFileNameW(L".", L"wtf", 0, tmp);
    if (u == 0) {
        wchar_t dir[MAX_PATH];
        if (GetTempPathW(MAX_PATH, dir) == 0) {
            free(copy);
            return WT_ERR_WIN32;
        }
        if (GetTempFileNameW(dir, L"wtf", 0, tmp) == 0) {
            free(copy);
            return WT_ERR_WIN32;
        }
    }
    h = CreateFileW(tmp, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS,
                    FILE_ATTRIBUTE_TEMPORARY, NULL);
    if (h == INVALID_HANDLE_VALUE) {
        free(copy);
        return WT_ERR_WIN32;
    }
    if (!WriteFile(h, copy, (DWORD)len, &n, NULL) || n != (DWORD)len) {
        CloseHandle(h);
        DeleteFileW(tmp);
        free(copy);
        return WT_ERR_WIN32;
    }
    CloseHandle(h);
    free(copy);
    StringCchCopyW(f->temp_path, ARRAYSIZE(f->temp_path), tmp);
    StringCchCopyW(f->full_path, ARRAYSIZE(f->full_path), tmp);
    return wt_fleet_hash_and_crc_file(f);
}

static WT_Result wt_fleet_inspect_reports(WT_FleetFile *files, size_t count,
                                          int redact, FILE *status_out)
{
    int seen_major = 0;
    size_t i;

    for (i = 0; i < count; ++i) {
        WT_FleetFile *f = &files[i];
        char *body = NULL;
        size_t body_len = 0;
        WT_Result r;
        int major;

        /* History extras are already schema-checked if they came from collect
         * of report dirs; still validate every JSON entry under reports/. */
        if (strncmp(f->zip_name, "reports/", 8) != 0) {
            continue;
        }

        r = wt_fleet_read_all(f->full_path, &body, &body_len);
        if (r != WT_OK) {
            return r;
        }

        if (!wt_fleet_json_get_string(body, "schema_version", f->schema_version,
                                      sizeof(f->schema_version))) {
            f->schema_version[0] = '\0';
        }
        major = wt_fleet_schema_major(f->schema_version);
        f->schema_major = major;
        (void)wt_fleet_json_get_string(body, "hostname", f->hostname,
                                       sizeof(f->hostname));
        f->high_count = wt_fleet_count_high(body);

        if (major == 0) {
            if (status_out != NULL) {
                fprintf(status_out,
                        "wintune: fleet pack: missing or invalid schema_version "
                        "in %s (schema 2 required)\n",
                        f->base_utf8);
            } else {
                fprintf(stderr,
                        "wintune: fleet pack: missing or invalid schema_version "
                        "in %s (schema 2 required)\n",
                        f->base_utf8);
            }
            free(body);
            return WT_ERR_INVALID_ARGUMENT;
        }
        if (seen_major == 0) {
            seen_major = major;
        } else if (seen_major != major) {
            fprintf(stderr,
                    "wintune: fleet pack: mixed schema — %s is %d.x, pack "
                    "already has schema %d.x reports\n",
                    f->base_utf8, major, seen_major);
            free(body);
            return WT_ERR_INVALID_ARGUMENT;
        }
        if (major != 2) {
            fprintf(stderr,
                    "wintune: fleet pack: %s has schema_version '%s' "
                    "(schema 2 required)\n",
                    f->base_utf8, f->schema_version);
            free(body);
            return WT_ERR_INVALID_ARGUMENT;
        }

        if (redact) {
            r = wt_fleet_write_temp_redacted(f, body, body_len);
            free(body);
            if (r != WT_OK) {
                return r;
            }
            StringCchCopyA(f->hostname, sizeof(f->hostname), "redacted");
        } else {
            free(body);
        }
    }
    return WT_OK;
}

static WT_Result wt_fleet_write_host_csv(const wchar_t *zip_path,
                                         const WT_FleetFile *files, size_t count,
                                         wchar_t out_csv[520])
{
    wchar_t csv_path[520];
    size_t zlen;
    FILE *fp;
    size_t i;
    errno_t err;

    if (zip_path == NULL || files == NULL) {
        return WT_ERR_INVALID_ARGUMENT;
    }
    StringCchCopyW(csv_path, ARRAYSIZE(csv_path), zip_path);
    zlen = wcslen(csv_path);
    if (zlen >= 4 && _wcsicmp(csv_path + zlen - 4, L".zip") == 0) {
        csv_path[zlen - 4] = L'\0';
    }
    StringCchCatW(csv_path, ARRAYSIZE(csv_path), L".csv");

    err = _wfopen_s(&fp, csv_path, L"wb");
    if (err != 0 || fp == NULL) {
        return WT_ERR_WIN32;
    }
    fputs("file,hostname,schema_version,high_count\n", fp);
    for (i = 0; i < count; ++i) {
        if (strncmp(files[i].zip_name, "reports/", 8) != 0) {
            continue;
        }
        fprintf(fp, "%s,%s,%s,%u\n", files[i].base_utf8,
                files[i].hostname[0] ? files[i].hostname : "",
                files[i].schema_version[0] ? files[i].schema_version : "",
                files[i].high_count);
    }
    fclose(fp);
    if (out_csv != NULL) {
        StringCchCopyW(out_csv, 520, csv_path);
    }
    return WT_OK;
}

static void wt_fleet_cleanup_temps(WT_FleetFile *files, size_t count)
{
    size_t i;
    if (files == NULL) {
        return;
    }
    for (i = 0; i < count; ++i) {
        if (files[i].temp_path[0] != L'\0') {
            DeleteFileW(files[i].temp_path);
            files[i].temp_path[0] = L'\0';
        }
    }
}

static int wt_fleet_is_skipped_name(const wchar_t *name)
{
    if (name == NULL) {
        return 1;
    }
    if (_wcsicmp(name, L"manifest.json") == 0) {
        return 1;
    }
    if (_wcsicmp(name, L"CHECKSUMS.sha256") == 0) {
        return 1;
    }
    if (_wcsicmp(name, L"SHA256SUMS") == 0) {
        return 1;
    }
    return 0;
}

static int wt_fleet_has_json_ext(const wchar_t *name)
{
    size_t n;
    if (name == NULL) {
        return 0;
    }
    n = wcslen(name);
    if (n < 5) {
        return 0;
    }
    return _wcsicmp(name + n - 5, L".json") == 0;
}

static WT_Result wt_fleet_wide_to_utf8(const wchar_t *ws, char *out, size_t out_cap)
{
    if (ws == NULL || out == NULL || out_cap == 0) {
        return WT_ERR_INVALID_ARGUMENT;
    }
    if (!wt_utf8_from_wide(ws, out, out_cap)) {
        /* Truncation or conversion failure — filenames must fit the slot. */
        return WT_ERR_WIN32;
    }
    return WT_OK;
}

static WT_Result wt_fleet_hash_and_crc_file(WT_FleetFile *f)
{
    HANDLE h;
    unsigned char buf[64 * 1024];
    unsigned long crc = 0xffffffffu;
    BCRYPT_ALG_HANDLE alg = NULL;
    BCRYPT_HASH_HANDLE hash = NULL;
    NTSTATUS st;
    DWORD obj_len = 0;
    DWORD cb = 0;
    unsigned char *obj = NULL;
    unsigned char dig[32];
    WT_Result rc = WT_OK;
    unsigned long long total = 0;

    if (f == NULL) {
        return WT_ERR_INVALID_ARGUMENT;
    }

    h = CreateFileW(f->full_path, GENERIC_READ, FILE_SHARE_READ, NULL,
                    OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) {
        DWORD err = GetLastError();
        if (err == ERROR_ACCESS_DENIED) {
            return WT_ERR_ACCESS_DENIED;
        }
        if (err == ERROR_FILE_NOT_FOUND || err == ERROR_PATH_NOT_FOUND) {
            return WT_ERR_NOT_FOUND;
        }
        return WT_ERR_WIN32;
    }

    st = BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, NULL, 0);
    if (!NT_SUCCESS(st)) {
        rc = WT_ERR_WIN32;
        goto done;
    }
    st = BCryptGetProperty(alg, BCRYPT_OBJECT_LENGTH, (PUCHAR)&obj_len,
                           sizeof(obj_len), &cb, 0);
    if (!NT_SUCCESS(st) || obj_len == 0) {
        rc = WT_ERR_WIN32;
        goto done;
    }
    obj = (unsigned char *)HeapAlloc(GetProcessHeap(), 0, obj_len);
    if (obj == NULL) {
        rc = WT_ERR_OUT_OF_MEMORY;
        goto done;
    }
    st = BCryptCreateHash(alg, &hash, obj, obj_len, NULL, 0, 0);
    if (!NT_SUCCESS(st)) {
        rc = WT_ERR_WIN32;
        goto done;
    }

    for (;;) {
        DWORD n = 0;
        if (!ReadFile(h, buf, (DWORD)sizeof(buf), &n, NULL)) {
            rc = WT_ERR_WIN32;
            goto done;
        }
        if (n == 0) {
            break;
        }
        total += n;
        if (total > WT_FLEET_PACK_MAX_BYTES) {
            rc = WT_ERR_NOT_SUPPORTED;
            goto done;
        }
        crc = wt_crc32_update(crc, buf, n);
        st = BCryptHashData(hash, buf, n, 0);
        if (!NT_SUCCESS(st)) {
            rc = WT_ERR_WIN32;
            goto done;
        }
    }

    st = BCryptFinishHash(hash, dig, 32, 0);
    if (!NT_SUCCESS(st)) {
        rc = WT_ERR_WIN32;
        goto done;
    }

    f->size = total;
    f->crc32 = crc ^ 0xffffffffu;
    memcpy(f->sha256, dig, 32);

done:
    if (hash != NULL) {
        BCryptDestroyHash(hash);
    }
    if (obj != NULL) {
        HeapFree(GetProcessHeap(), 0, obj);
    }
    if (alg != NULL) {
        BCryptCloseAlgorithmProvider(alg, 0);
    }
    CloseHandle(h);
    return rc;
}

static int wt_fleet_file_cmp(const void *a, const void *b)
{
    const WT_FleetFile *fa = (const WT_FleetFile *)a;
    const WT_FleetFile *fb = (const WT_FleetFile *)b;
    return _stricmp(fa->base_utf8, fb->base_utf8);
}

static WT_Result wt_fleet_collect(const wchar_t *input_dir, WT_FleetFile **out_files,
                                  size_t *out_count)
{
    wchar_t pattern[MAX_PATH];
    WIN32_FIND_DATAW fd;
    HANDLE find = INVALID_HANDLE_VALUE;
    WT_FleetFile *files = NULL;
    size_t count = 0;
    size_t cap = 0;
    HRESULT hr;

    if (input_dir == NULL || out_files == NULL || out_count == NULL) {
        return WT_ERR_INVALID_ARGUMENT;
    }
    *out_files = NULL;
    *out_count = 0;

    hr = StringCchPrintfW(pattern, MAX_PATH, L"%ls\\*", input_dir);
    if (FAILED(hr)) {
        return WT_ERR_INVALID_ARGUMENT;
    }

    find = FindFirstFileW(pattern, &fd);
    if (find == INVALID_HANDLE_VALUE) {
        DWORD err = GetLastError();
        if (err == ERROR_FILE_NOT_FOUND) {
            return WT_OK;
        }
        if (err == ERROR_PATH_NOT_FOUND) {
            return WT_ERR_NOT_FOUND;
        }
        if (err == ERROR_ACCESS_DENIED) {
            return WT_ERR_ACCESS_DENIED;
        }
        return WT_ERR_WIN32;
    }

    do {
        WT_FleetFile *slot;
        WT_Result r;

        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
            continue;
        }
        if (!wt_fleet_has_json_ext(fd.cFileName)) {
            continue;
        }
        if (wt_fleet_is_skipped_name(fd.cFileName)) {
            continue;
        }
        if (count >= WT_FLEET_PACK_MAX_FILES) {
            FindClose(find);
            free(files);
            return WT_ERR_NOT_SUPPORTED;
        }

        if (count == cap) {
            size_t ncap = (cap == 0) ? 16u : cap * 2u;
            WT_FleetFile *nf =
                (WT_FleetFile *)realloc(files, ncap * sizeof(WT_FleetFile));
            if (nf == NULL) {
                FindClose(find);
                free(files);
                return WT_ERR_OUT_OF_MEMORY;
            }
            files = nf;
            cap = ncap;
        }

        slot = &files[count];
        memset(slot, 0, sizeof(*slot));
        hr = StringCchPrintfW(slot->full_path, MAX_PATH, L"%ls\\%ls", input_dir,
                              fd.cFileName);
        if (FAILED(hr)) {
            FindClose(find);
            free(files);
            return WT_ERR_INVALID_ARGUMENT;
        }

        r = wt_fleet_wide_to_utf8(fd.cFileName, slot->base_utf8,
                                  sizeof(slot->base_utf8));
        if (r != WT_OK) {
            FindClose(find);
            free(files);
            return r;
        }
        hr = StringCchPrintfA(slot->zip_name, sizeof(slot->zip_name),
                              "reports/%s", slot->base_utf8);
        if (FAILED(hr)) {
            FindClose(find);
            free(files);
            return WT_ERR_INVALID_ARGUMENT;
        }

        r = wt_fleet_hash_and_crc_file(slot);
        if (r != WT_OK) {
            FindClose(find);
            free(files);
            return r;
        }
        if (slot->size > 0xffffffffu) {
            FindClose(find);
            free(files);
            return WT_ERR_NOT_SUPPORTED;
        }
        count++;
    } while (FindNextFileW(find, &fd));

    FindClose(find);

    if (count > 1) {
        qsort(files, count, sizeof(WT_FleetFile), wt_fleet_file_cmp);
    }

    *out_files = files;
    *out_count = count;
    return WT_OK;
}

static char *wt_fleet_build_checksums(const WT_FleetFile *files, size_t count,
                                      size_t *out_len)
{
    size_t cap = count * 96u + 64u;
    size_t len = 0;
    char *buf;
    size_t i;

    if (out_len == NULL) {
        return NULL;
    }
    *out_len = 0;
    buf = (char *)malloc(cap);
    if (buf == NULL) {
        return NULL;
    }
    buf[0] = '\0';

    for (i = 0; i < count; ++i) {
        char hex[65];
        char line[360];
        size_t line_len;
        HRESULT hr;

        wt_sha256_hex(files[i].sha256, hex);
        hr = StringCchPrintfA(line, sizeof(line), "%s  %s\n", hex,
                              files[i].zip_name);
        if (FAILED(hr)) {
            free(buf);
            return NULL;
        }
        line_len = strlen(line);
        if (len + line_len + 1 > cap) {
            size_t ncap = cap * 2u + line_len;
            char *nb = (char *)realloc(buf, ncap);
            if (nb == NULL) {
                free(buf);
                return NULL;
            }
            buf = nb;
            cap = ncap;
        }
        memcpy(buf + len, line, line_len + 1);
        len += line_len;
    }

    *out_len = len;
    return buf;
}

static char *wt_fleet_build_manifest(const WT_FleetFile *files, size_t count,
                                     const char *created_utc, size_t *out_len)
{
    char *buf = NULL;
    size_t size = 0;
    FILE *mem = NULL;
    WT_JsonWriter w;
    size_t i;

    if (out_len == NULL) {
        return NULL;
    }
    *out_len = 0;

#if defined(_MSC_VER)
    if (tmpfile_s(&mem) != 0) {
        mem = NULL;
    }
#else
    mem = tmpfile();
#endif
    if (mem == NULL) {
        return NULL;
    }

    wt_json_init(&w, mem);
    wt_json_set_compact(&w, 0);
    wt_json_begin_object(&w);
    wt_json_key(&w, "schema_version");
    wt_json_string(&w, "1.0");
    wt_json_key(&w, "kind");
    wt_json_string(&w, "wintune_fleet_pack");
    wt_json_key(&w, "tool");
    wt_json_string(&w, "wintune");
    wt_json_key(&w, "tool_version");
    wt_json_string(&w, WT_VERSION_STRING);
    wt_json_key(&w, "created_utc");
    wt_json_string(&w, created_utc != NULL ? created_utc : "");
    wt_json_key(&w, "local_only");
    wt_json_bool(&w, 1);
    wt_json_key(&w, "upload");
    wt_json_bool(&w, 0);
    wt_json_key(&w, "file_count");
    wt_json_uint64(&w, (unsigned long long)count);
    wt_json_key(&w, "files");
    wt_json_begin_array(&w);
    for (i = 0; i < count; ++i) {
        char hex[65];
        wt_sha256_hex(files[i].sha256, hex);
        wt_json_begin_object(&w);
        wt_json_key(&w, "name");
        wt_json_string(&w, files[i].zip_name);
        wt_json_key(&w, "size_bytes");
        wt_json_uint64(&w, files[i].size);
        wt_json_key(&w, "sha256");
        wt_json_string(&w, hex);
        wt_json_end_object(&w);
    }
    wt_json_end_array(&w);
    wt_json_end_object(&w);
    wt_json_finish(&w);
    fflush(mem);

    if (fseek(mem, 0, SEEK_END) != 0) {
        fclose(mem);
        return NULL;
    }
    {
        long len = ftell(mem);
        if (len < 0) {
            fclose(mem);
            return NULL;
        }
        size = (size_t)len;
    }
    if (fseek(mem, 0, SEEK_SET) != 0) {
        fclose(mem);
        return NULL;
    }
    buf = (char *)malloc(size + 1u);
    if (buf == NULL) {
        fclose(mem);
        return NULL;
    }
    if (fread(buf, 1, size, mem) != size) {
        free(buf);
        fclose(mem);
        return NULL;
    }
    buf[size] = '\0';
    fclose(mem);
    *out_len = size;
    return buf;
}

static WT_Result wt_fleet_append_history(WT_FleetFile **files_io, size_t *count_io)
{
    wchar_t hist_dir[MAX_PATH];
    WT_FleetFile *extra = NULL;
    size_t extra_n = 0;
    size_t i;
    WT_Result r;

    if (files_io == NULL || count_io == NULL) {
        return WT_ERR_INVALID_ARGUMENT;
    }
    if (wt_paths_history_dir(hist_dir, ARRAYSIZE(hist_dir)) != WT_OK) {
        return WT_OK;
    }
    if (GetFileAttributesW(hist_dir) == INVALID_FILE_ATTRIBUTES) {
        return WT_OK;
    }
    r = wt_fleet_collect(hist_dir, &extra, &extra_n);
    if (r == WT_ERR_NOT_FOUND || extra_n == 0) {
        free(extra);
        return WT_OK;
    }
    if (r != WT_OK) {
        return r;
    }
    for (i = 0; i < extra_n; ++i) {
        /* Rewrite zip path from reports/ to history/ */
        char base[260];
        StringCchCopyA(base, sizeof(base), extra[i].base_utf8);
        StringCchPrintfA(extra[i].zip_name, sizeof(extra[i].zip_name),
                         "history/%s", base);
    }
    {
        WT_FleetFile *merged =
            (WT_FleetFile *)realloc(*files_io,
                                    (*count_io + extra_n) * sizeof(WT_FleetFile));
        if (merged == NULL) {
            free(extra);
            return WT_ERR_OUT_OF_MEMORY;
        }
        memcpy(merged + *count_io, extra, extra_n * sizeof(WT_FleetFile));
        *files_io = merged;
        *count_io += extra_n;
        free(extra);
    }
    return WT_OK;
}

WT_Result wt_fleet_pack(const wchar_t *input_dir, const wchar_t *output_zip,
                        FILE *status_out, size_t *out_report_count,
                        char out_zip_sha256_hex[65])
{
    return wt_fleet_pack_ex2(input_dir, output_zip, 0, 0, status_out,
                             out_report_count, out_zip_sha256_hex, NULL);
}

WT_Result wt_fleet_pack_ex(const wchar_t *input_dir, const wchar_t *output_zip,
                           int include_history, FILE *status_out,
                           size_t *out_report_count,
                           char out_zip_sha256_hex[65])
{
    return wt_fleet_pack_ex2(input_dir, output_zip, include_history, 0,
                             status_out, out_report_count, out_zip_sha256_hex,
                             NULL);
}

WT_Result wt_fleet_pack_ex2(const wchar_t *input_dir, const wchar_t *output_zip,
                            int include_history, int redact, FILE *status_out,
                            size_t *out_report_count,
                            char out_zip_sha256_hex[65],
                            wchar_t out_csv_path[520])
{
    WT_FleetFile *files = NULL;
    size_t count = 0;
    WT_Result r;
    WT_ZipWriter zip;
    char created[32];
    char *checksums = NULL;
    size_t checksums_len = 0;
    char *manifest = NULL;
    size_t manifest_len = 0;
    unsigned char zip_digest[32];
    char zip_hex[65];
    wchar_t csv_path[520];
    size_t i;
    DWORD attrs;

    memset(&zip, 0, sizeof(zip));
    zip_hex[0] = '\0';
    csv_path[0] = L'\0';
    if (out_report_count != NULL) {
        *out_report_count = 0;
    }
    if (out_zip_sha256_hex != NULL) {
        out_zip_sha256_hex[0] = '\0';
    }
    if (out_csv_path != NULL) {
        out_csv_path[0] = L'\0';
    }

    if (input_dir == NULL || input_dir[0] == L'\0' || output_zip == NULL ||
        output_zip[0] == L'\0') {
        return WT_ERR_INVALID_ARGUMENT;
    }

    attrs = GetFileAttributesW(input_dir);
    if (attrs == INVALID_FILE_ATTRIBUTES) {
        DWORD err = GetLastError();
        if (err == ERROR_FILE_NOT_FOUND || err == ERROR_PATH_NOT_FOUND) {
            return WT_ERR_NOT_FOUND;
        }
        if (err == ERROR_ACCESS_DENIED) {
            return WT_ERR_ACCESS_DENIED;
        }
        return WT_ERR_WIN32;
    }
    if ((attrs & FILE_ATTRIBUTE_DIRECTORY) == 0) {
        return WT_ERR_INVALID_ARGUMENT;
    }

    r = wt_fleet_collect(input_dir, &files, &count);
    if (r != WT_OK) {
        return r;
    }
    if (count == 0) {
        free(files);
        return WT_ERR_NOT_FOUND;
    }

    /* Phase 141–142: schema 2 only; reject mixed majors with filename. */
    r = wt_fleet_inspect_reports(files, count, redact, status_out);
    if (r != WT_OK) {
        wt_fleet_cleanup_temps(files, count);
        free(files);
        return r;
    }

    if (include_history) {
        r = wt_fleet_append_history(&files, &count);
        if (r != WT_OK) {
            wt_fleet_cleanup_temps(files, count);
            free(files);
            return r;
        }
    }

    if (wt_now_iso8601_utc(created, sizeof(created)) != WT_OK) {
        StringCchCopyA(created, sizeof(created), "");
    }

    checksums = wt_fleet_build_checksums(files, count, &checksums_len);
    manifest = wt_fleet_build_manifest(files, count, created, &manifest_len);
    if (checksums == NULL || manifest == NULL) {
        free(checksums);
        free(manifest);
        wt_fleet_cleanup_temps(files, count);
        free(files);
        return WT_ERR_OUT_OF_MEMORY;
    }

    r = wt_zip_begin(&zip, output_zip);
    if (r != WT_OK) {
        free(checksums);
        free(manifest);
        wt_fleet_cleanup_temps(files, count);
        free(files);
        return r;
    }

    r = wt_zip_add_bytes(&zip, "manifest.json", manifest, manifest_len);
    if (r != WT_OK) {
        goto fail_zip;
    }
    r = wt_zip_add_bytes(&zip, "CHECKSUMS.sha256", checksums, checksums_len);
    if (r != WT_OK) {
        goto fail_zip;
    }

    for (i = 0; i < count; ++i) {
        r = wt_zip_add_path(&zip, files[i].zip_name, files[i].full_path,
                            files[i].crc32, (unsigned long)files[i].size);
        if (r != WT_OK) {
            goto fail_zip;
        }
    }

    r = wt_zip_finish(&zip);
    if (r != WT_OK) {
        free(checksums);
        free(manifest);
        wt_fleet_cleanup_temps(files, count);
        free(files);
        return r;
    }

    free(checksums);
    free(manifest);

    /* Phase 143: host CSV beside the ZIP. */
    (void)wt_fleet_write_host_csv(output_zip, files, count, csv_path);

    if (wt_sha256_file(output_zip, zip_digest) == WT_OK) {
        wt_sha256_hex(zip_digest, zip_hex);
    } else {
        zip_hex[0] = '\0';
    }

    if (status_out != NULL) {
        fprintf(status_out, "WinTune fleet pack\n");
        fprintf(status_out, "  Input:   %ls\n", input_dir);
        fprintf(status_out, "  Output:  %ls\n", output_zip);
        if (csv_path[0] != L'\0') {
            fprintf(status_out, "  Host CSV: %ls\n", csv_path);
        }
        fprintf(status_out, "  Reports: %zu JSON file(s) (schema 2)\n", count);
        if (redact) {
            fprintf(status_out, "  Redact:  hostname/username stripped in pack\n");
        }
        fprintf(status_out, "  Local only (no upload; no fleet upload command)\n");
        if (zip_hex[0] != '\0') {
            fprintf(status_out, "  ZIP SHA-256: %s\n", zip_hex);
        }
        fprintf(status_out,
                "  Contents: manifest.json, CHECKSUMS.sha256, reports/*\n");
    }

    if (out_report_count != NULL) {
        *out_report_count = count;
    }
    if (out_zip_sha256_hex != NULL && zip_hex[0] != '\0') {
        memcpy(out_zip_sha256_hex, zip_hex, 65);
    }
    if (out_csv_path != NULL && csv_path[0] != L'\0') {
        StringCchCopyW(out_csv_path, 520, csv_path);
    }

    wt_fleet_cleanup_temps(files, count);
    free(files);
    return WT_OK;

fail_zip:
    wt_zip_abort(&zip);
    free(checksums);
    free(manifest);
    wt_fleet_cleanup_temps(files, count);
    free(files);
    return r;
}

/* ---- Phase 145: pack diff ------------------------------------------------ */

typedef struct WT_FleetHostSnap {
    char key[260]; /* basename or hostname */
    char high_ids[2048]; /* sorted unique ids joined by \n */
} WT_FleetHostSnap;

static void wt_fleet_collect_high_ids(const char *json, char *out, size_t cap)
{
    const char *p;
    size_t len = 0;
    if (out == NULL || cap == 0) {
        return;
    }
    out[0] = '\0';
    if (json == NULL) {
        return;
    }
    p = json;
    while ((p = strstr(p, "\"id\"")) != NULL) {
        char id[64];
        const char *sev;
        char *q;
        p += 4;
        while (*p == ' ' || *p == '\t' || *p == ':' || *p == '\n' || *p == '\r') {
            ++p;
        }
        if (*p != '"') {
            continue;
        }
        ++p;
        q = id;
        while (*p != '\0' && *p != '"' && (size_t)(q - id) + 1 < sizeof(id)) {
            *q++ = *p++;
        }
        *q = '\0';
        if (id[0] == '\0') {
            continue;
        }
        /* Look ahead a short window for high/critical severity. */
        sev = p;
        {
            const char *window_end = p + 400;
            const char *hit = NULL;
            const char *s = sev;
            while (s < window_end && *s != '\0') {
                if (strncmp(s, "\"severity\"", 10) == 0) {
                    hit = s;
                    break;
                }
                if (*s == '}' && s > sev + 10) {
                    break;
                }
                ++s;
            }
            if (hit == NULL) {
                continue;
            }
            hit += 10;
            while (*hit == ' ' || *hit == '\t' || *hit == ':' || *hit == '\n' ||
                   *hit == '\r') {
                ++hit;
            }
            if (strncmp(hit, "\"high\"", 6) != 0 &&
                strncmp(hit, "\"critical\"", 10) != 0) {
                continue;
            }
        }
        if (len > 0 && len + 1 < cap) {
            out[len++] = '\n';
            out[len] = '\0';
        }
        if (len + strlen(id) + 1 < cap) {
            memcpy(out + len, id, strlen(id) + 1);
            len += strlen(id);
        }
    }
}

static WT_Result wt_fleet_load_pack_hosts(const wchar_t *zip,
                                          WT_FleetHostSnap **out, size_t *out_n)
{
    WT_ZipReadEntry *entries = NULL;
    size_t entry_n = 0;
    WT_FleetHostSnap *hosts = NULL;
    size_t host_n = 0;
    size_t i;
    WT_Result r;

    if (out == NULL || out_n == NULL) {
        return WT_ERR_INVALID_ARGUMENT;
    }
    *out = NULL;
    *out_n = 0;

    r = wt_zip_list_store(zip, &entries, &entry_n);
    if (r != WT_OK) {
        return r;
    }
    for (i = 0; i < entry_n; ++i) {
        char *body = NULL;
        size_t body_len = 0;
        WT_FleetHostSnap *slot;
        char host[128];
        const char *base;

        if (strncmp(entries[i].name, "reports/", 8) != 0) {
            continue;
        }
        r = wt_zip_read_entry_bytes(zip, &entries[i], &body, &body_len);
        if (r != WT_OK) {
            free(entries);
            free(hosts);
            return r;
        }
        hosts = (WT_FleetHostSnap *)realloc(
            hosts, (host_n + 1u) * sizeof(WT_FleetHostSnap));
        if (hosts == NULL) {
            free(body);
            free(entries);
            return WT_ERR_OUT_OF_MEMORY;
        }
        slot = &hosts[host_n];
        memset(slot, 0, sizeof(*slot));
        base = entries[i].name + 8;
        if (wt_fleet_json_get_string(body, "hostname", host, sizeof(host)) &&
            host[0] != '\0' && strcmp(host, "redacted") != 0) {
            StringCchCopyA(slot->key, sizeof(slot->key), host);
        } else {
            StringCchCopyA(slot->key, sizeof(slot->key), base);
        }
        wt_fleet_collect_high_ids(body, slot->high_ids, sizeof(slot->high_ids));
        host_n++;
        free(body);
    }
    free(entries);
    *out = hosts;
    *out_n = host_n;
    return WT_OK;
}

static int wt_fleet_host_cmp(const void *a, const void *b)
{
    const WT_FleetHostSnap *ha = (const WT_FleetHostSnap *)a;
    const WT_FleetHostSnap *hb = (const WT_FleetHostSnap *)b;
    return _stricmp(ha->key, hb->key);
}

WT_Result wt_fleet_pack_diff(const wchar_t *zip_a, const wchar_t *zip_b,
                             FILE *status_out, size_t *out_changed_hosts)
{
    WT_FleetHostSnap *a = NULL;
    WT_FleetHostSnap *b = NULL;
    size_t na = 0;
    size_t nb = 0;
    size_t i;
    size_t j;
    size_t changed = 0;
    WT_Result r;

    if (out_changed_hosts != NULL) {
        *out_changed_hosts = 0;
    }
    if (zip_a == NULL || zip_b == NULL) {
        return WT_ERR_INVALID_ARGUMENT;
    }

    r = wt_fleet_load_pack_hosts(zip_a, &a, &na);
    if (r != WT_OK) {
        return r;
    }
    r = wt_fleet_load_pack_hosts(zip_b, &b, &nb);
    if (r != WT_OK) {
        free(a);
        return r;
    }
    if (na > 1) {
        qsort(a, na, sizeof(*a), wt_fleet_host_cmp);
    }
    if (nb > 1) {
        qsort(b, nb, sizeof(*b), wt_fleet_host_cmp);
    }

    if (status_out != NULL) {
        fprintf(status_out, "WinTune fleet pack diff\n");
        fprintf(status_out, "  A: %ls (%zu host report(s))\n", zip_a, na);
        fprintf(status_out, "  B: %ls (%zu host report(s))\n", zip_b, nb);
        fprintf(status_out, "Hosts whose high/critical findings changed:\n");
    }

    for (i = 0; i < nb; ++i) {
        int found = 0;
        for (j = 0; j < na; ++j) {
            if (_stricmp(b[i].key, a[j].key) == 0) {
                found = 1;
                if (strcmp(b[i].high_ids, a[j].high_ids) != 0) {
                    changed++;
                    if (status_out != NULL) {
                        fprintf(status_out, "  %s\n", b[i].key);
                    }
                }
                break;
            }
        }
        if (!found) {
            changed++;
            if (status_out != NULL) {
                fprintf(status_out, "  %s (new in B)\n", b[i].key);
            }
        }
    }
    for (i = 0; i < na; ++i) {
        int found = 0;
        for (j = 0; j < nb; ++j) {
            if (_stricmp(a[i].key, b[j].key) == 0) {
                found = 1;
                break;
            }
        }
        if (!found) {
            changed++;
            if (status_out != NULL) {
                fprintf(status_out, "  %s (only in A)\n", a[i].key);
            }
        }
    }

    if (status_out != NULL) {
        if (changed == 0) {
            fprintf(status_out, "  (none)\n");
        }
        fprintf(status_out, "Changed hosts: %zu\n", changed);
    }
    if (out_changed_hosts != NULL) {
        *out_changed_hosts = changed;
    }
    free(a);
    free(b);
    return WT_OK;
}
