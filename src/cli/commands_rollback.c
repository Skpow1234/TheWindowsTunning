#include "cli/commands_rollback.h"
#include "actions/rollback.h"
#include "cli/cli.h"
#include "cli/cli_exit.h"
#include "cli/exit_codes.h"
#include "common/error.h"

#include <windows.h>
#include <stdio.h>
#include <wchar.h>

static int wt_rollback_apply_id(const WT_CliOptions *opts, const wchar_t *id)
{
    WT_Result r = wt_rollback_apply(id, opts != NULL ? opts->yes : 0);
    if (r == WT_OK) {
        if (!wt_cli_is_json_mode(opts)) {
            wprintf(L"Rollback '%ls' applied.\n", id);
        } else {
            wprintf(L"{\"command\":\"rollback\",\"ok\":true,\"id\":\"%ls\"}\n",
                    id);
        }
        return WT_EXIT_OK;
    }
    if (r == WT_ERR_CANCELLED) {
        return wt_cli_exit_from_result(opts, r, L"rollback",
                                       "Cancelled. Nothing was changed.");
    }
    if (r == WT_ERR_NOT_FOUND) {
        char msg[256];
        snprintf(msg, sizeof(msg),
                 "No rollback record with id '%ls'.", id);
        return wt_cli_exit_from_result(opts, r, L"rollback", msg);
    }
    if (r == WT_ERR_NOT_SUPPORTED) {
        return wt_cli_exit_from_result(
            opts, r, L"rollback",
            "This rollback record is audit-only (e.g. service restart) "
            "and cannot restore prior runtime state.");
    }
    return wt_cli_exit_from_result(opts, r, L"rollback",
                                   wt_result_to_string(r));
}

int wt_cmd_rollback(const WT_CliOptions *opts)
{
    const wchar_t *sub = (opts != NULL) ? opts->arg1 : NULL;

    if (sub == NULL || wcscmp(sub, L"list") == 0) {
        if (opts != NULL && opts->json) {
            wt_cli_configure_json_output(opts);
        }
        WT_Result r = wt_rollback_list(stdout, (opts != NULL) ? opts->json : 0);
        return wt_cli_exit_from_result(opts, r, L"rollback", NULL);
    }

    if (wcscmp(sub, L"apply") == 0) {
        if (opts == NULL || opts->arg2 == NULL) {
            fprintf(stderr,
                    "wintune: rollback apply requires an id\n"
                    "Usage: wintune rollback apply <id>\n"
                    "List ids with 'wintune rollback list'.\n"
                    "Or use: wintune rollback last\n");
            return wt_cli_exit_usage(opts, L"rollback",
                                     "rollback apply requires an id");
        }
        return wt_rollback_apply_id(opts, opts->arg2);
    }

    /* Phase 90: apply the newest rollback record. */
    if (wcscmp(sub, L"last") == 0) {
        wchar_t id[48];
        WT_Result r = wt_rollback_latest_id(id, ARRAYSIZE(id));
        if (r == WT_ERR_NOT_FOUND) {
            return wt_cli_exit_from_result(
                opts, r, L"rollback",
                "No rollback records found. Nothing to undo");
        }
        if (r != WT_OK) {
            return wt_cli_exit_from_result(opts, r, L"rollback",
                                           wt_result_to_string(r));
        }
        if (!wt_cli_is_json_mode(opts)) {
            wprintf(L"Newest rollback record: %ls\n", id);
        }
        return wt_rollback_apply_id(opts, id);
    }

    fwprintf(stderr,
             L"wintune: unknown rollback subcommand '%ls'. "
             L"Use 'list', 'apply', or 'last'.\n",
             sub);
    return wt_cli_exit_usage(opts, L"rollback", "unknown rollback subcommand");
}
