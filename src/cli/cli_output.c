#include "cli/cli_output.h"

#include <string.h>

FILE *wt_cli_output_begin(WT_CliOutput *o, const wchar_t *path)
{
    wchar_t dir[MAX_PATH];
    wchar_t *slash;
    size_t dir_len;
    FILE *f = NULL;

    if (o == NULL) {
        return NULL;
    }
    memset(o, 0, sizeof(*o));

    if (path == NULL || path[0] == L'\0') {
        o->fp = stdout;
        return o->fp;
    }

    if (wcslen(path) >= MAX_PATH) {
        fwprintf(stderr, L"wintune: output path is too long\n");
        return NULL;
    }
    wcsncpy_s(o->dest, MAX_PATH, path, _TRUNCATE);

    /* Sibling directory for the temp so MoveFileEx stays same-volume. */
    wcsncpy_s(dir, MAX_PATH, path, _TRUNCATE);
    slash = wcsrchr(dir, L'\\');
    if (slash == NULL) {
        slash = wcsrchr(dir, L'/');
    }
    if (slash != NULL) {
        slash[1] = L'\0';
    } else {
        wcsncpy_s(dir, MAX_PATH, L".", _TRUNCATE);
    }
    dir_len = wcslen(dir);
    if (dir_len == 0) {
        wcsncpy_s(dir, MAX_PATH, L".", _TRUNCATE);
    }

    if (GetTempFileNameW(dir, L"wt", 0, o->temp) == 0) {
        fwprintf(stderr, L"wintune: could not create temp file for '%ls'\n",
                 path);
        memset(o, 0, sizeof(*o));
        return NULL;
    }

    if (_wfopen_s(&f, o->temp, L"wb") != 0 || f == NULL) {
        DeleteFileW(o->temp);
        fwprintf(stderr, L"wintune: could not open temp output for '%ls'\n",
                 path);
        memset(o, 0, sizeof(*o));
        return NULL;
    }

    o->fp = f;
    o->is_temp = 1;
    return o->fp;
}

WT_Result wt_cli_output_end(WT_CliOutput *o, int ok)
{
    WT_Result r = WT_OK;

    if (o == NULL) {
        return WT_ERR_INVALID_ARGUMENT;
    }
    if (!o->is_temp) {
        o->fp = NULL;
        return WT_OK;
    }

    if (o->fp != NULL) {
        if (fclose(o->fp) != 0) {
            ok = 0;
            r = WT_ERR_WIN32;
        }
        o->fp = NULL;
    }

    if (ok) {
        if (!MoveFileExW(o->temp, o->dest,
                         MOVEFILE_REPLACE_EXISTING | MOVEFILE_COPY_ALLOWED |
                             MOVEFILE_WRITE_THROUGH)) {
            fwprintf(stderr,
                     L"wintune: could not replace output file '%ls' "
                     L"(err=%lu)\n",
                     o->dest, GetLastError());
            DeleteFileW(o->temp);
            r = WT_ERR_WIN32;
        }
    } else {
        DeleteFileW(o->temp);
    }

    o->is_temp = 0;
    o->temp[0] = L'\0';
    o->dest[0] = L'\0';
    return r;
}
