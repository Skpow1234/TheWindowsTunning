#include "common/error.h"

#include <stdio.h>
#include <string.h>
#include <windows.h>
#include <strsafe.h>

static unsigned long g_err_win32 = 0;
static unsigned long g_err_pdh = 0;
static int g_err_win32_set = 0;
static int g_err_pdh_set = 0;

const char *wt_result_to_string(WT_Result result)
{
    switch (result) {
    case WT_OK:                   return "OK";
    case WT_ERR_UNKNOWN:          return "unknown error";
    case WT_ERR_INVALID_ARGUMENT: return "invalid argument";
    case WT_ERR_OUT_OF_MEMORY:    return "out of memory";
    case WT_ERR_WIN32:            return "Win32 error";
    case WT_ERR_PDH:              return "PDH error";
    case WT_ERR_ACCESS_DENIED:    return "access denied";
    case WT_ERR_NOT_SUPPORTED:    return "not supported";
    case WT_ERR_NOT_FOUND:        return "not found";
    case WT_ERR_BUFFER_TOO_SMALL: return "buffer too small";
    case WT_ERR_TIMEOUT:          return "timeout";
    case WT_ERR_CANCELLED:        return "cancelled";
    default:                      return "unrecognized result";
    }
}

void wt_error_clear_detail(void)
{
    g_err_win32 = 0;
    g_err_pdh = 0;
    g_err_win32_set = 0;
    g_err_pdh_set = 0;
}

void wt_error_set_win32(unsigned long code)
{
    g_err_win32 = code;
    g_err_win32_set = 1;
    g_err_pdh = 0;
    g_err_pdh_set = 0;
}

void wt_error_set_pdh(unsigned long status)
{
    g_err_pdh = status;
    g_err_pdh_set = 1;
    g_err_win32 = 0;
    g_err_win32_set = 0;
}

unsigned long wt_error_win32(void)
{
    return g_err_win32_set ? g_err_win32 : 0;
}

unsigned long wt_error_pdh(void)
{
    return g_err_pdh_set ? g_err_pdh : 0;
}

const char *wt_error_next_step(WT_Result result)
{
    switch (result) {
    case WT_ERR_ACCESS_DENIED:
        return "Retry from an elevated shell, or: wintune service install "
               "then --via-service";
    case WT_ERR_NOT_FOUND:
        return "Check the id/path, or run: wintune help <command>";
    case WT_ERR_CANCELLED:
        return "Re-run with --yes to confirm";
    case WT_ERR_NOT_SUPPORTED:
        return "See: wintune help apply  (allow-listed actions only)";
    case WT_ERR_OUT_OF_MEMORY:
        return "Close other apps and retry";
    case WT_ERR_TIMEOUT:
        return "Retry with a longer --interval / --duration";
    case WT_ERR_INVALID_ARGUMENT:
        return "Run: wintune help <command>";
    case WT_ERR_PDH:
        return "Retry; if it persists, repair counters (admin): lodctr /R";
    case WT_ERR_WIN32:
        return "Retry with --verbose, or run: wintune help <command>";
    case WT_ERR_BUFFER_TOO_SMALL:
        return "Retry; report the command if it keeps failing";
    case WT_OK:
        return "";
    default:
        return "Run: wintune help  or retry with --verbose";
    }
}

void wt_error_format_message(WT_Result result,
                             const char *message,
                             char *out,
                             size_t out_cap)
{
    const char *base;
    const char *next;
    char code[64];

    if (out == NULL || out_cap == 0) {
        return;
    }
    out[0] = '\0';

    base = (message != NULL && message[0] != '\0') ? message
                                                 : wt_result_to_string(result);
    /* Already enriched by a prior call — keep stable. */
    if (strstr(base, "Next:") != NULL) {
        strncpy_s(out, out_cap, base, _TRUNCATE);
        return;
    }

    code[0] = '\0';
    if (g_err_win32_set) {
        snprintf(code, sizeof(code), " (win32=%lu)", g_err_win32);
    } else if (g_err_pdh_set) {
        snprintf(code, sizeof(code), " (pdh=0x%08lX)", g_err_pdh);
    } else if (result == WT_ERR_WIN32) {
        snprintf(code, sizeof(code), " (win32)");
    } else if (result == WT_ERR_PDH) {
        snprintf(code, sizeof(code), " (pdh)");
    }

    next = wt_error_next_step(result);
    if (next != NULL && next[0] != '\0') {
        snprintf(out, out_cap, "%s%s. Next: %s", base, code, next);
    } else {
        snprintf(out, out_cap, "%s%s", base, code);
    }
}

WT_Result wt_format_win32_error(unsigned long error_code,
                                wchar_t *buffer,
                                size_t buffer_count)
{
    if (buffer == NULL || buffer_count == 0) {
        return WT_ERR_INVALID_ARGUMENT;
    }

    DWORD written = FormatMessageW(
        FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
        NULL,
        (DWORD)error_code,
        MAKELANGID(LANG_NEUTRAL, SUBLANG_DEFAULT),
        buffer,
        (DWORD)buffer_count,
        NULL);

    if (written == 0) {
        /* No system text available; emit a numeric fallback. */
        StringCchPrintfW(buffer, buffer_count, L"Win32 error %lu", error_code);
        return WT_OK;
    }

    /* Trim trailing carriage returns / line feeds / spaces. */
    while (written > 0) {
        wchar_t c = buffer[written - 1];
        if (c == L'\r' || c == L'\n' || c == L' ' || c == L'\t') {
            buffer[--written] = L'\0';
        } else {
            break;
        }
    }

    return WT_OK;
}
