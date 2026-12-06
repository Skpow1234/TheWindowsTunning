#include "cli/cli_exit.h"

#include "cli/exit_codes.h"
#include "output/json_error.h"

#include <stdio.h>
#include <string.h>

static struct {
    WT_Result result;
    char message[768];
    int valid;
    int printed;
} g_cli_last_error;

void wt_cli_set_last_error(WT_Result result, const char *message)
{
    g_cli_last_error.result = result;
    g_cli_last_error.valid = 1;
    g_cli_last_error.printed = 0;
    if (message != NULL) {
        strncpy_s(g_cli_last_error.message, sizeof(g_cli_last_error.message),
                  message, _TRUNCATE);
    } else {
        g_cli_last_error.message[0] = '\0';
    }
}

void wt_cli_clear_last_error(void)
{
    g_cli_last_error.valid = 0;
    g_cli_last_error.printed = 0;
    g_cli_last_error.message[0] = '\0';
    wt_error_clear_detail();
}

static void wt_cli_maybe_emit_json_error(const WT_CliOptions *opts,
                                         const wchar_t *command,
                                         WT_Result result,
                                         const char *message,
                                         int exit_code)
{
    if (opts == NULL || !opts->json_errors) {
        return;
    }

    FILE *out = (opts->json || wt_cli_is_json_mode(opts)) ? stdout : stderr;
    wt_json_emit_error(out, opts, command, result, message, exit_code);
}

static void wt_cli_print_failure(const WT_CliOptions *opts, const char *msg)
{
    /* JSON success output uses stdout; keep human failures on stderr even in
     * --json mode so pipes stay clean. Skip when the caller already printed. */
    if (msg == NULL || msg[0] == '\0') {
        return;
    }
    if (g_cli_last_error.printed) {
        return;
    }
    (void)opts;
    fprintf(stderr, "wintune: %s\n", msg);
    g_cli_last_error.printed = 1;
}

int wt_cli_exit_from_result(const WT_CliOptions *opts,
                            WT_Result result,
                            const wchar_t *command,
                            const char *message)
{
    char enriched[768];
    const char *msg;
    int code;

    if (result == WT_OK) {
        wt_cli_clear_last_error();
        return WT_EXIT_OK;
    }

    msg = message;
    if (msg == NULL || msg[0] == '\0') {
        if (g_cli_last_error.valid && g_cli_last_error.message[0] != '\0') {
            msg = g_cli_last_error.message;
        } else {
            msg = wt_result_to_string(result);
        }
    }

    wt_error_format_message(result, msg, enriched, sizeof(enriched));
    wt_cli_set_last_error(result, enriched);
    /* Preserve OS/PDH detail across set_last_error's clear? set_last_error no
     * longer clears detail — only wt_cli_clear_last_error does. */
    code = wt_exit_code_from_result(result);
    wt_cli_print_failure(opts, enriched);
    wt_cli_maybe_emit_json_error(opts, command, result, enriched, code);
    return code;
}

int wt_cli_finish(const WT_CliOptions *opts, int rc, const wchar_t *command)
{
    if (rc == WT_EXIT_OK) {
        wt_cli_clear_last_error();
        return WT_EXIT_OK;
    }

    if (rc == WT_EXIT_USAGE || rc == 2) {
        WT_Result r = WT_ERR_INVALID_ARGUMENT;
        char enriched[768];
        const char *msg = g_cli_last_error.valid && g_cli_last_error.message[0] != '\0'
                              ? g_cli_last_error.message
                              : "invalid usage";
        wt_error_format_message(r, msg, enriched, sizeof(enriched));
        wt_cli_set_last_error(r, enriched);
        wt_cli_print_failure(opts, enriched);
        wt_cli_maybe_emit_json_error(opts, command, r, enriched, WT_EXIT_USAGE);
        return WT_EXIT_USAGE;
    }

    if (rc == WT_EXIT_NOT_IMPLEMENTED) {
        char enriched[768];
        wt_error_format_message(WT_ERR_NOT_SUPPORTED, "command not implemented yet",
                                enriched, sizeof(enriched));
        wt_cli_print_failure(opts, enriched);
        wt_cli_maybe_emit_json_error(opts, command, WT_ERR_NOT_SUPPORTED,
                                     enriched, WT_EXIT_NOT_IMPLEMENTED);
        return WT_EXIT_NOT_IMPLEMENTED;
    }

    /* Specific exit codes from wt_cli_exit_from_result (already emitted). */
    if (rc != 1 && rc != WT_EXIT_ERROR) {
        return rc;
    }

    WT_Result result = WT_ERR_UNKNOWN;
    const char *msg = "command failed";
    char enriched[768];
    if (g_cli_last_error.valid) {
        result = g_cli_last_error.result;
        if (g_cli_last_error.message[0] != '\0') {
            msg = g_cli_last_error.message;
        } else {
            msg = wt_result_to_string(result);
        }
    }

    wt_error_format_message(result, msg, enriched, sizeof(enriched));
    wt_cli_set_last_error(result, enriched);
    wt_cli_print_failure(opts, enriched);

    int code = wt_exit_code_from_result(result);
    wt_cli_maybe_emit_json_error(opts, command, result, enriched, code);
    return code;
}

int wt_cli_exit_usage(const WT_CliOptions *opts,
                      const wchar_t *command,
                      const char *message)
{
    char enriched[768];
    wt_error_format_message(WT_ERR_INVALID_ARGUMENT, message, enriched,
                            sizeof(enriched));
    wt_cli_set_last_error(WT_ERR_INVALID_ARGUMENT, enriched);
    wt_cli_print_failure(opts, enriched);
    wt_cli_maybe_emit_json_error(opts, command, WT_ERR_INVALID_ARGUMENT,
                                 enriched, WT_EXIT_USAGE);
    return WT_EXIT_USAGE;
}
