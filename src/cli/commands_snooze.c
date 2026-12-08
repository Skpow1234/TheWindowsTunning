#include "cli/commands_snooze.h"
#include "cli/cli.h"
#include "cli/cli_exit.h"
#include "cli/exit_codes.h"
#include "common/error.h"
#include "common/utf8.h"
#include "core/snooze.h"

#include <stdio.h>
#include <wchar.h>

int wt_cmd_snooze(const WT_CliOptions *opts)
{
    const wchar_t *sub = (opts != NULL) ? opts->arg1 : NULL;
    unsigned days = WT_SNOOZE_DEFAULT_DAYS;
    char id_u8[64];
    WT_Result r;

    if (opts != NULL && opts->days > 0) {
        days = (unsigned)opts->days;
        if (days > WT_SNOOZE_MAX_DAYS) {
            days = WT_SNOOZE_MAX_DAYS;
        }
    }

    if (sub == NULL || wcscmp(sub, L"list") == 0) {
        if (opts != NULL && opts->json) {
            wt_cli_configure_json_output(opts);
        }
        r = wt_snooze_list(stdout, (opts != NULL) ? opts->json : 0);
        return wt_cli_exit_from_result(opts, r, L"snooze", NULL);
    }

    if (wcscmp(sub, L"clear") == 0) {
        const char *clear_id = NULL;
        if (opts != NULL && opts->arg2 != NULL) {
            if (!wt_utf8_from_wide(opts->arg2, id_u8, sizeof(id_u8)) ||
                id_u8[0] == '\0') {
                return wt_cli_exit_usage(opts, L"snooze",
                                         "invalid recommendation id");
            }
            clear_id = id_u8;
        }
        r = wt_snooze_clear(clear_id);
        if (r != WT_OK) {
            return wt_cli_exit_from_result(opts, r, L"snooze",
                                           wt_result_to_string(r));
        }
        if (wt_cli_is_json_mode(opts)) {
            if (clear_id != NULL) {
                printf("{\"command\":\"snooze clear\",\"ok\":true,\"id\":\"%s\"}\n",
                       clear_id);
            } else {
                fputs("{\"command\":\"snooze clear\",\"ok\":true,\"id\":null}\n",
                      stdout);
            }
        } else if (clear_id != NULL) {
            printf("Cleared snooze for %s.\n", clear_id);
        } else {
            fputs("Cleared all snoozed recommendations.\n", stdout);
        }
        return WT_EXIT_OK;
    }

    /* Default: snooze <id> [--days N] */
    if (!wt_utf8_from_wide(sub, id_u8, sizeof(id_u8)) || id_u8[0] == '\0') {
        return wt_cli_exit_usage(opts, L"snooze", "invalid recommendation id");
    }
    r = wt_snooze_add(id_u8, days);
    if (r == WT_ERR_BUFFER_TOO_SMALL) {
        return wt_cli_exit_from_result(
            opts, r, L"snooze",
            "Snooze list is full. Clear one with: wintune snooze clear <ID>");
    }
    if (r != WT_OK) {
        return wt_cli_exit_from_result(opts, r, L"snooze",
                                       wt_result_to_string(r));
    }
    if (wt_cli_is_json_mode(opts)) {
        printf("{\"command\":\"snooze\",\"ok\":true,\"id\":\"%s\",\"days\":%u}\n",
               id_u8, days);
    } else {
        printf("Snoozed %s for %u day%s. Hidden from recommend/doctor until then.\n",
               id_u8, days, (days == 1u) ? "" : "s");
        fputs("Clear with: wintune snooze clear ", stdout);
        fputs(id_u8, stdout);
        fputc('\n', stdout);
    }
    return WT_EXIT_OK;
}
