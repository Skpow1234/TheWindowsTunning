#include "common/utf8.h"

#include <stdlib.h>
#include <string.h>
#include <windows.h>

int wt_utf8_from_wide(const wchar_t *ws, char *out, size_t cap)
{
    int needed;
    int n;

    if (out == NULL || cap == 0) {
        return 0;
    }
    out[0] = '\0';
    if (ws == NULL) {
        ws = L"";
    }

    needed = WideCharToMultiByte(CP_UTF8, 0, ws, -1, NULL, 0, NULL, NULL);
    if (needed <= 0) {
        return 0;
    }
    if ((size_t)needed > cap) {
        n = WideCharToMultiByte(CP_UTF8, 0, ws, -1, out, (int)cap, NULL, NULL);
        if (n <= 0) {
            out[0] = '\0';
        } else {
            out[cap - 1] = '\0';
        }
        return 0;
    }

    n = WideCharToMultiByte(CP_UTF8, 0, ws, -1, out, (int)cap, NULL, NULL);
    if (n <= 0) {
        out[0] = '\0';
        return 0;
    }
    return 1;
}

char *wt_utf8_dup_wide(const wchar_t *ws)
{
    int needed;
    int n;
    char *buf;

    if (ws == NULL) {
        ws = L"";
    }
    needed = WideCharToMultiByte(CP_UTF8, 0, ws, -1, NULL, 0, NULL, NULL);
    if (needed <= 0) {
        buf = (char *)malloc(1);
        if (buf != NULL) {
            buf[0] = '\0';
        }
        return buf;
    }
    buf = (char *)malloc((size_t)needed);
    if (buf == NULL) {
        return NULL;
    }
    n = WideCharToMultiByte(CP_UTF8, 0, ws, -1, buf, needed, NULL, NULL);
    if (n <= 0) {
        buf[0] = '\0';
    }
    return buf;
}
