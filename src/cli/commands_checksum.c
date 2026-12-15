#include "cli/commands_checksum.h"

#include "cli/cli_exit.h"
#include "cli/exit_codes.h"
#include "common/error.h"
#include "common/sha256.h"
#include "output/json.h"
#include "platform/time.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>
#include <strsafe.h>

static void wt_checksum_usage(void)
{
    fprintf(stderr,
            "Usage:\n"
            "  wintune checksum <file.zip> [--sidecar <path.sha256>]\n"
            "\n"
            "Verifies a downloaded release zip against its SHA-256 sidecar\n"
            "(default: <file>.sha256, format: '<hash>  <name>').\n");
}

static WT_Result wt_checksum_read_sidecar(const wchar_t *path, char *out_hex,
                                          size_t hex_cap, char *out_name,
                                          size_t name_cap)
{
    HANDLE h;
    char buf[512];
    DWORD n = 0;
    size_t i;
    size_t j;

    if (path == NULL || out_hex == NULL || hex_cap < 65) {
        return WT_ERR_INVALID_ARGUMENT;
    }
    out_hex[0] = '\0';
    if (out_name != NULL && name_cap > 0) {
        out_name[0] = '\0';
    }

    h = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING,
                    FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) {
        DWORD err = GetLastError();
        if (err == ERROR_FILE_NOT_FOUND || err == ERROR_PATH_NOT_FOUND) {
            return WT_ERR_NOT_FOUND;
        }
        if (err == ERROR_ACCESS_DENIED) {
            return WT_ERR_ACCESS_DENIED;
        }
        return WT_ERR_WIN32;
    }
    if (!ReadFile(h, buf, (DWORD)sizeof(buf) - 1u, &n, NULL)) {
        CloseHandle(h);
        return WT_ERR_WIN32;
    }
    CloseHandle(h);
    buf[n] = '\0';

    /* Skip UTF-8 BOM if present. */
    i = 0;
    if ((unsigned char)buf[0] == 0xEFu && (unsigned char)buf[1] == 0xBBu &&
        (unsigned char)buf[2] == 0xBFu) {
        i = 3;
    }
    while (buf[i] == ' ' || buf[i] == '\t') {
        ++i;
    }
    j = 0;
    while (buf[i] != '\0' &&
           ((buf[i] >= '0' && buf[i] <= '9') ||
            (buf[i] >= 'a' && buf[i] <= 'f') ||
            (buf[i] >= 'A' && buf[i] <= 'F'))) {
        if (j + 1 < hex_cap) {
            char c = buf[i];
            if (c >= 'A' && c <= 'F') {
                c = (char)(c - 'A' + 'a');
            }
            out_hex[j++] = c;
        }
        ++i;
    }
    out_hex[j] = '\0';
    if (j != 64) {
        return WT_ERR_INVALID_ARGUMENT;
    }

    while (buf[i] == ' ' || buf[i] == '\t') {
        ++i;
    }
    if (out_name != NULL && name_cap > 0) {
        j = 0;
        while (buf[i] != '\0' && buf[i] != '\r' && buf[i] != '\n') {
            if (j + 1 < name_cap) {
                out_name[j++] = buf[i];
            }
            ++i;
        }
        out_name[j] = '\0';
    }
    return WT_OK;
}

int wt_cmd_checksum(const WT_CliOptions *opts)
{
    const wchar_t *zip;
    wchar_t sidecar[MAX_PATH];
    unsigned char dig[32];
    char actual[65];
    char expected[65];
    char sidecar_name[260];
    WT_Result r;
    int match;

    if (opts == NULL) {
        return WT_EXIT_USAGE;
    }

    zip = opts->arg1;
    if (zip == NULL || zip[0] == L'\0') {
        wt_checksum_usage();
        return wt_cli_exit_usage(opts, L"checksum",
                                 "checksum requires a zip path");
    }

    if (opts->input_path != NULL && opts->input_path[0] != L'\0') {
        /* Allow --sidecar via --input for consistency with other commands. */
        StringCchCopyW(sidecar, ARRAYSIZE(sidecar), opts->input_path);
    } else if (FAILED(StringCchPrintfW(sidecar, ARRAYSIZE(sidecar), L"%ls.sha256",
                                       zip))) {
        return wt_cli_exit_from_result(opts, WT_ERR_BUFFER_TOO_SMALL, L"checksum",
                                       "sidecar path too long");
    }

    if (GetFileAttributesW(zip) == INVALID_FILE_ATTRIBUTES) {
        return wt_cli_exit_from_result(opts, WT_ERR_NOT_FOUND, L"checksum",
                                       "zip file not found");
    }

    r = wt_checksum_read_sidecar(sidecar, expected, sizeof(expected),
                                 sidecar_name, sizeof(sidecar_name));
    if (r == WT_ERR_NOT_FOUND) {
        fwprintf(stderr, L"wintune: sidecar not found: %ls\n", sidecar);
        return wt_cli_exit_from_result(opts, r, L"checksum",
                                       "sidecar .sha256 not found");
    }
    if (r != WT_OK) {
        return wt_cli_exit_from_result(opts, r, L"checksum",
                                       "invalid or unreadable .sha256 sidecar");
    }

    r = wt_sha256_file(zip, dig);
    if (r != WT_OK) {
        return wt_cli_exit_from_result(opts, r, L"checksum",
                                       "failed to hash zip");
    }
    wt_sha256_hex(dig, actual);
    match = (_stricmp(actual, expected) == 0);

    if (wt_cli_is_json_mode(opts)) {
        WT_JsonWriter w;
        char created[32];
        wt_cli_configure_json_output(opts);
        wt_json_init(&w, stdout);
        wt_json_begin_object(&w);
        wt_json_emit_schema_meta(&w, "checksum_result");
        wt_json_key(&w, "kind");
        wt_json_string(&w, "checksum_result");
        wt_json_key(&w, "created_utc");
        if (wt_now_iso8601_utc(created, sizeof(created)) == WT_OK) {
            wt_json_string(&w, created);
        } else {
            wt_json_string(&w, "");
        }
        wt_json_key(&w, "file");
        wt_json_wstring(&w, zip);
        wt_json_key(&w, "sidecar");
        wt_json_wstring(&w, sidecar);
        wt_json_key(&w, "expected_sha256");
        wt_json_string(&w, expected);
        wt_json_key(&w, "actual_sha256");
        wt_json_string(&w, actual);
        wt_json_key(&w, "match");
        wt_json_bool(&w, match);
        wt_json_end_object(&w);
        wt_json_finish(&w);
        return match ? WT_EXIT_OK : WT_EXIT_ERROR;
    }

    if (match) {
        printf("OK  SHA-256 matches\n");
        printf("  File:     %ls\n", zip);
        printf("  Sidecar:  %ls\n", sidecar);
        printf("  SHA-256:  %s\n", actual);
        return WT_EXIT_OK;
    }

    fprintf(stderr, "MISMATCH  SHA-256 does not match sidecar\n");
    fwprintf(stderr, L"  File:     %ls\n", zip);
    fwprintf(stderr, L"  Sidecar:  %ls\n", sidecar);
    fprintf(stderr, "  Expected: %s\n", expected);
    fprintf(stderr, "  Actual:   %s\n", actual);
    return WT_EXIT_ERROR;
}
