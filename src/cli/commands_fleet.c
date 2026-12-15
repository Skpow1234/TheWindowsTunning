#include "cli/commands_fleet.h"

#include "cli/cli_exit.h"
#include "cli/exit_codes.h"
#include "common/error.h"
#include "fleet/fleet_pack.h"
#include "output/json.h"
#include "platform/time.h"

#include <stdio.h>
#include <wchar.h>

static void wt_fleet_print_usage(void)
{
    fprintf(stderr,
            "Usage:\n"
            "  wintune fleet pack --input <dir> --output <file.zip>\n"
            "                     [--include-history] [--redact]\n"
            "  wintune fleet diff --input <a.zip> --output <b.zip>\n"
            "\n"
            "Bundles *.json scan reports (schema 2 only) into a local ZIP with\n"
            "manifest.json, CHECKSUMS.sha256, and a host CSV beside the ZIP.\n"
            "Never uploads — there is no 'fleet upload' command.\n"
            "--redact blanks hostname/username in packed copies.\n"
            "diff lists hosts whose high/critical findings changed.\n"
            "\n"
            "Defaults:\n"
            "  pack --output fleet-pack.zip\n");
}

static int wt_fleet_emit_pack_json(const WT_CliOptions *opts, const wchar_t *input,
                                   const wchar_t *output, size_t report_count,
                                   const char *zip_sha256, const wchar_t *csv,
                                   int redact)
{
    WT_JsonWriter w;
    char created[32];

    wt_cli_configure_json_output(opts);
    wt_json_init(&w, stdout);
    wt_json_begin_object(&w);
    wt_json_emit_schema_meta(&w, "fleet_pack_result");
    wt_json_key(&w, "kind");
    wt_json_string(&w, "fleet_pack_result");
    wt_json_key(&w, "created_utc");
    if (wt_now_iso8601_utc(created, sizeof(created)) == WT_OK) {
        wt_json_string(&w, created);
    } else {
        wt_json_string(&w, "");
    }
    wt_json_key(&w, "input");
    wt_json_wstring(&w, input);
    wt_json_key(&w, "output");
    wt_json_wstring(&w, output);
    if (csv != NULL && csv[0] != L'\0') {
        wt_json_key(&w, "host_csv");
        wt_json_wstring(&w, csv);
    }
    wt_json_key(&w, "report_count");
    wt_json_uint64(&w, (unsigned long long)report_count);
    wt_json_key(&w, "redact");
    wt_json_bool(&w, redact);
    wt_json_key(&w, "local_only");
    wt_json_bool(&w, 1);
    wt_json_key(&w, "upload");
    wt_json_bool(&w, 0);
    if (zip_sha256 != NULL && zip_sha256[0] != '\0') {
        wt_json_key(&w, "zip_sha256");
        wt_json_string(&w, zip_sha256);
    }
    wt_json_end_object(&w);
    wt_json_finish(&w);
    return WT_EXIT_OK;
}

static int wt_fleet_cmd_pack(const WT_CliOptions *opts)
{
    const wchar_t *input;
    const wchar_t *output;
    WT_Result r;
    size_t report_count = 0;
    char zip_hex[65];
    wchar_t csv_path[520];

    input = opts->input_path;
    if (input == NULL || input[0] == L'\0') {
        fprintf(stderr, "wintune: fleet pack requires --input <dir>\n");
        wt_fleet_print_usage();
        return wt_cli_exit_usage(opts, L"fleet", "fleet pack requires --input");
    }

    output = opts->output_path;
    if (output == NULL || output[0] == L'\0') {
        output = L"fleet-pack.zip";
    }

    zip_hex[0] = '\0';
    csv_path[0] = L'\0';
    r = wt_fleet_pack_ex2(input, output, opts->include_history, opts->redact,
                          wt_cli_is_json_mode(opts) ? NULL : stdout,
                          &report_count, zip_hex, csv_path);
    if (r != WT_OK) {
        const char *msg = wt_result_to_string(r);
        if (r == WT_ERR_NOT_FOUND) {
            msg = "No JSON report files found in --input (or path missing).";
        } else if (r == WT_ERR_INVALID_ARGUMENT) {
            msg = "Invalid path, or a report failed schema 2 validation "
                  "(see message above for the file name).";
        } else if (r == WT_ERR_NOT_SUPPORTED) {
            msg = "Too many files or a report exceeds the pack size limit.";
        }
        return wt_cli_exit_from_result(opts, r, L"fleet", msg);
    }

    if (wt_cli_is_json_mode(opts)) {
        return wt_fleet_emit_pack_json(opts, input, output, report_count, zip_hex,
                                       csv_path, opts->redact);
    }
    return WT_EXIT_OK;
}

static int wt_fleet_cmd_diff(const WT_CliOptions *opts)
{
    const wchar_t *a;
    const wchar_t *b;
    WT_Result r;
    size_t changed = 0;

    a = opts->input_path;
    b = opts->output_path;
    if (a == NULL || a[0] == L'\0' || b == NULL || b[0] == L'\0') {
        fprintf(stderr,
                "wintune: fleet diff requires --input <a.zip> --output <b.zip>\n");
        wt_fleet_print_usage();
        return wt_cli_exit_usage(opts, L"fleet",
                                 "fleet diff requires --input and --output");
    }

    if (wt_cli_is_json_mode(opts)) {
        WT_JsonWriter w;
        r = wt_fleet_pack_diff(a, b, NULL, &changed);
        if (r != WT_OK) {
            return wt_cli_exit_from_result(opts, r, L"fleet",
                                           wt_result_to_string(r));
        }
        wt_cli_configure_json_output(opts);
        wt_json_init(&w, stdout);
        wt_json_begin_object(&w);
        wt_json_emit_schema_meta(&w, "fleet_diff_result");
        wt_json_key(&w, "kind");
        wt_json_string(&w, "fleet_diff_result");
        wt_json_key(&w, "input");
        wt_json_wstring(&w, a);
        wt_json_key(&w, "output");
        wt_json_wstring(&w, b);
        wt_json_key(&w, "changed_hosts");
        wt_json_uint64(&w, (unsigned long long)changed);
        wt_json_key(&w, "local_only");
        wt_json_bool(&w, 1);
        wt_json_key(&w, "upload");
        wt_json_bool(&w, 0);
        wt_json_end_object(&w);
        wt_json_finish(&w);
        return WT_EXIT_OK;
    }

    r = wt_fleet_pack_diff(a, b, stdout, &changed);
    if (r != WT_OK) {
        return wt_cli_exit_from_result(opts, r, L"fleet", wt_result_to_string(r));
    }
    return WT_EXIT_OK;
}

int wt_cmd_fleet(const WT_CliOptions *opts)
{
    const wchar_t *sub;

    if (opts == NULL) {
        return WT_EXIT_USAGE;
    }

    sub = opts->arg1;
    if (sub == NULL) {
        wt_fleet_print_usage();
        return wt_cli_exit_usage(opts, L"fleet", "missing fleet subcommand");
    }

    if (wcscmp(sub, L"pack") == 0) {
        return wt_fleet_cmd_pack(opts);
    }
    if (wcscmp(sub, L"diff") == 0) {
        return wt_fleet_cmd_diff(opts);
    }
    if (wcscmp(sub, L"upload") == 0) {
        fprintf(stderr,
                "wintune: there is no fleet upload command. Packs stay local.\n");
        return wt_cli_exit_usage(opts, L"fleet", "no fleet upload by design");
    }

    fwprintf(stderr,
             L"wintune: unknown fleet subcommand '%ls'. Use 'pack' or 'diff'.\n",
             sub);
    wt_fleet_print_usage();
    return wt_cli_exit_usage(opts, L"fleet", "unknown fleet subcommand");
}
