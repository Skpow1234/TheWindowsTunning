#include "cli/commands_check_update.h"

#include "cli/cli_exit.h"
#include "cli/exit_codes.h"
#include "common/error.h"
#include "output/json.h"
#include "platform/time.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>
#include <winhttp.h>
#include <strsafe.h>

#pragma comment(lib, "winhttp.lib")

#ifndef WT_VERSION_STRING
#define WT_VERSION_STRING "0.1.0"
#endif

/* Public GitHub API only — no machine id, scan, or report payload. */
#define WT_UPDATE_HOST L"api.github.com"
#define WT_UPDATE_PATH \
    L"/repos/Skpow1234/TheWindowsTunning/releases/latest"

static int wt_update_json_get_string(const char *buf, const char *key,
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

static void wt_update_normalize_tag(char *tag)
{
    if (tag == NULL) {
        return;
    }
    if ((tag[0] == 'v' || tag[0] == 'V') &&
        (tag[1] >= '0' && tag[1] <= '9')) {
        memmove(tag, tag + 1, strlen(tag));
    }
}

static WT_Result wt_update_http_get(char **out_body, size_t *out_len)
{
    HINTERNET session = NULL;
    HINTERNET connect = NULL;
    HINTERNET request = NULL;
    DWORD status = 0;
    DWORD status_sz = sizeof(status);
    char *body = NULL;
    size_t cap = 0;
    size_t len = 0;
    WT_Result rc = WT_OK;

    if (out_body == NULL || out_len == NULL) {
        return WT_ERR_INVALID_ARGUMENT;
    }
    *out_body = NULL;
    *out_len = 0;

    session = WinHttpOpen(L"WinTune-check-update",
                          WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
                          WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (session == NULL) {
        return WT_ERR_WIN32;
    }
    WinHttpSetTimeouts(session, 5000, 5000, 10000, 10000);

    connect = WinHttpConnect(session, WT_UPDATE_HOST, INTERNET_DEFAULT_HTTPS_PORT, 0);
    if (connect == NULL) {
        rc = WT_ERR_WIN32;
        goto done;
    }

    request = WinHttpOpenRequest(connect, L"GET", WT_UPDATE_PATH, NULL,
                                 WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
                                 WINHTTP_FLAG_SECURE);
    if (request == NULL) {
        rc = WT_ERR_WIN32;
        goto done;
    }

    /* Accept: application/vnd.github+json; send no body / no machine data. */
    if (!WinHttpAddRequestHeaders(
            request,
            L"Accept: application/vnd.github+json\r\n"
            L"X-GitHub-Api-Version: 2022-11-28\r\n",
            (ULONG)-1L, WINHTTP_ADDREQ_FLAG_ADD)) {
        rc = WT_ERR_WIN32;
        goto done;
    }

    if (!WinHttpSendRequest(request, WINHTTP_NO_ADDITIONAL_HEADERS, 0,
                            WINHTTP_NO_REQUEST_DATA, 0, 0, 0) ||
        !WinHttpReceiveResponse(request, NULL)) {
        rc = WT_ERR_WIN32;
        goto done;
    }

    if (!WinHttpQueryHeaders(request,
                             WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                             WINHTTP_HEADER_NAME_BY_INDEX, &status, &status_sz,
                             WINHTTP_NO_HEADER_INDEX)) {
        rc = WT_ERR_WIN32;
        goto done;
    }
    if (status != 200) {
        rc = (status == 404) ? WT_ERR_NOT_FOUND : WT_ERR_WIN32;
        goto done;
    }

    for (;;) {
        DWORD avail = 0;
        DWORD n = 0;
        if (!WinHttpQueryDataAvailable(request, &avail)) {
            rc = WT_ERR_WIN32;
            goto done;
        }
        if (avail == 0) {
            break;
        }
        if (len + avail + 1 > cap) {
            size_t ncap = (cap == 0) ? (size_t)avail + 4096u : cap * 2u;
            while (ncap < len + avail + 1) {
                ncap *= 2u;
            }
            if (ncap > 2u * 1024u * 1024u) {
                rc = WT_ERR_NOT_SUPPORTED;
                goto done;
            }
            {
                char *nb = (char *)realloc(body, ncap);
                if (nb == NULL) {
                    rc = WT_ERR_OUT_OF_MEMORY;
                    goto done;
                }
                body = nb;
                cap = ncap;
            }
        }
        if (!WinHttpReadData(request, body + len, avail, &n)) {
            rc = WT_ERR_WIN32;
            goto done;
        }
        len += n;
    }
    if (body == NULL) {
        body = (char *)malloc(1);
        if (body == NULL) {
            rc = WT_ERR_OUT_OF_MEMORY;
            goto done;
        }
        cap = 1;
    }
    body[len] = '\0';
    *out_body = body;
    *out_len = len;
    body = NULL;

done:
    free(body);
    if (request) {
        WinHttpCloseHandle(request);
    }
    if (connect) {
        WinHttpCloseHandle(connect);
    }
    if (session) {
        WinHttpCloseHandle(session);
    }
    return rc;
}

int wt_cmd_check_update(const WT_CliOptions *opts)
{
    char *body = NULL;
    size_t body_len = 0;
    char tag[64] = {0};
    char html_url[512] = {0};
    WT_Result r;
    int newer = 0;
    const char *local = WT_VERSION_STRING;

    if (opts == NULL) {
        return WT_EXIT_USAGE;
    }

    r = wt_update_http_get(&body, &body_len);
    if (r != WT_OK) {
        free(body);
        return wt_cli_exit_from_result(
            opts, r, L"check-update",
            "Could not reach GitHub releases (network or API error). "
            "This command is opt-in and sends no machine data.");
    }

    if (!wt_update_json_get_string(body, "tag_name", tag, sizeof(tag))) {
        free(body);
        return wt_cli_exit_from_result(opts, WT_ERR_WIN32, L"check-update",
                                       "Latest release JSON missing tag_name");
    }
    (void)wt_update_json_get_string(body, "html_url", html_url, sizeof(html_url));
    free(body);
    wt_update_normalize_tag(tag);

    /* Lexicographic compare is imperfect for semver prereleases but enough
     * for x.y.z tags WinTune ships. */
    if (strcmp(tag, local) != 0) {
        /* Prefer numeric-ish: if remote differs, report update available when
         * remote is not equal — user confirms via GitHub page. */
        newer = (strcmp(tag, local) > 0) ? 1 : 0;
        if (!newer) {
            /* Still surface remote tag when older/different build. */
            newer = 0;
        }
    }

    if (wt_cli_is_json_mode(opts)) {
        WT_JsonWriter w;
        char created[32];
        wt_cli_configure_json_output(opts);
        wt_json_init(&w, stdout);
        wt_json_begin_object(&w);
        wt_json_emit_schema_meta(&w, "check_update_result");
        wt_json_key(&w, "kind");
        wt_json_string(&w, "check_update_result");
        wt_json_key(&w, "created_utc");
        if (wt_now_iso8601_utc(created, sizeof(created)) == WT_OK) {
            wt_json_string(&w, created);
        } else {
            wt_json_string(&w, "");
        }
        wt_json_key(&w, "local_version");
        wt_json_string(&w, local);
        wt_json_key(&w, "latest_tag");
        wt_json_string(&w, tag);
        wt_json_key(&w, "update_available");
        wt_json_bool(&w, newer);
        if (html_url[0] != '\0') {
            wt_json_key(&w, "release_url");
            wt_json_string(&w, html_url);
        }
        wt_json_key(&w, "opt_in");
        wt_json_bool(&w, 1);
        wt_json_key(&w, "sends_machine_data");
        wt_json_bool(&w, 0);
        wt_json_end_object(&w);
        wt_json_finish(&w);
        return WT_EXIT_OK;
    }

    printf("WinTune update check (opt-in)\n");
    printf("  Local:   %s\n", local);
    printf("  Latest:  %s\n", tag);
    if (newer) {
        printf("  A newer release is available.\n");
        if (html_url[0] != '\0') {
            printf("  %s\n", html_url);
        }
    } else if (strcmp(tag, local) == 0) {
        printf("  You are on the latest release tag.\n");
    } else {
        printf("  Remote tag differs (not newer by string compare).\n");
        if (html_url[0] != '\0') {
            printf("  %s\n", html_url);
        }
    }
    printf("  Note: no machine data, scan, or report was sent.\n");
    return WT_EXIT_OK;
}
