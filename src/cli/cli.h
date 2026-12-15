#ifndef WINTUNE_CLI_H
#define WINTUNE_CLI_H

#include <wchar.h> /* wchar_t is a typedef in C, not a built-in keyword */

#ifndef WT_VERSION_STRING
#define WT_VERSION_STRING "0.1.0"
#endif

/* Parsed options shared by every command. Command-specific flags (e.g.
 * --limit, --watch) are parsed here too and simply ignored by commands that
 * do not use them. Numeric fields default to -1 to mean "not specified". */
typedef struct WT_CliOptions {
    int help;
    int version;
    int verbose;
    int debug;
    int json;
    int no_color;
    int no_unicode;
    int safe_terminal;
    int yes;
    int dry_run;                /* --dry-run / --preview (Phase 36) */
    int plan;                   /* --plan (Phase 38 doctor guided plan) */
    int next;                   /* --next (Phase 87: apply first reversible plan step) */
    const wchar_t *fail_on;     /* --fail-on high|critical (Phase 117; NULL = off) */
    const wchar_t *output_path; /* NULL unless --output <path> was given */
    const wchar_t *input_path;  /* NULL unless --input <path> was given */

    /* Command-specific options. */
    int watch;                  /* --watch */
    int no_recommendations;     /* --no-recommendations */
    long limit;                 /* --limit N         (-1 = default) */
    long page;                  /* --page N          (-1 = top-K, not a page) */
    long page_size;             /* --page-size N     (-1 = default page size) */
    long interval_ms;           /* --interval N      (-1 = default) */
    long duration_ms;           /* --duration N      (-1 = default) */
    long samples;               /* --samples N       (-1 = default) */
    long frames;                /* --frames N        TUI smoke: render N then quit */
    const wchar_t *sort;        /* --sort <key>      (NULL = default) */

    /* startup */
    int include_services;       /* --include-services */
    int include_tasks;          /* --include-tasks */
    int include_large;          /* --large (apps: include large installs) */
    int include_network;        /* --include-network (per-process TCP and UDP rates) */
    int tasks_logon;            /* --logon (tasks list filter) */
    long delay_seconds;         /* --seconds N (tasks/startup delay) */
    long days;                  /* --days N (Phase 92 snooze / 103 retention; -1 = default) */
    int include_history;        /* --include-history (Phase 105 fleet pack) */
    int redact;                 /* --redact (Phase 144 fleet pack / shared report) */
    int measured;               /* --measured (Phase 10 boot correlation) */
    int via_service;            /* --via-service (Phase 11 service IPC) */
    int json_errors;            /* --json-errors (machine-readable failures) */
    int compact_json;           /* --compact-json (minified JSON) */
    int ndjson;                 /* --ndjson (one JSON document per line) */
    const wchar_t *log_file_path; /* --log-file <path> */

    /* service install (wintune service install) */
    int service_auto_start;     /* --auto-start */
    const wchar_t *service_account; /* --account system|localservice|virtual|DOMAIN\User */
    const wchar_t *service_account_password; /* --account-password (custom only) */
    const wchar_t *service_profile; /* --profile balanced|performance|light|on-demand */
    const wchar_t *service_pipe_acl; /* --pipe-acl admin|admin-only */

    /* services filters (OR-combined; none == show all) */
    int svc_auto;               /* --auto */
    int svc_running;            /* --running */
    int svc_stopped;            /* --stopped */
    int svc_failed;             /* --failed */

    /* power */
    const wchar_t *set_value;   /* --set <plan>  (NULL = not given) */
    const wchar_t *set_mode;    /* --set-mode <mode> (Phase 91; NULL = not given) */

    /* report */
    const wchar_t *format;      /* --format text|json  (NULL = default) */

    /* tui */
    const wchar_t *theme;       /* --theme default|compact|mono|high-contrast|ssh */

    /* JSON schema pin (Phase 47): "1"/"1.0.0" legacy, "2"/"2.0.0" current */
    const wchar_t *schema_version;

    /* Positional arguments following the command, e.g.
     *   wintune apply WT-POWER-001       -> arg1 = "WT-POWER-001"
     *   wintune services restart <name>  -> arg1 = "restart", arg2 = "<name>"
     *   wintune startup disable <id>     -> arg1 = "disable",  arg2 = "<id>"
     *   wintune rollback apply <id>      -> arg1 = "apply",    arg2 = "<id>" */
    const wchar_t *arg1;
    const wchar_t *arg2;
} WT_CliOptions;

/* Parses arguments into `opts` and optional command name. Does not print usage
 * or dispatch. Returns WT_EXIT_OK on success, WT_EXIT_USAGE on bad flags. */
int wt_cli_parse_argv(int argc, wchar_t **argv, WT_CliOptions *opts,
                      const wchar_t **out_command);

/* Parses arguments, applies global options, and dispatches to a command.
 * Returns a process exit code (0 == success). */
int wt_cli_run(int argc, wchar_t **argv);

/* Returns 1 when the active command should emit JSON on stdout (--json or
 * report --format json). */
int wt_cli_is_json_mode(const WT_CliOptions *opts);

/* Applies conservative defaults after parsing: no color on piped stdout, JSON
 * mode, and --safe-terminal. Call once before dispatching a command. */
void wt_cli_apply_session_defaults(WT_CliOptions *opts);

/* User-facing hint on stderr. Suppressed in JSON mode so stdout stays clean
 * for automation (errors still use stderr directly). */
void wt_cli_user_note(const WT_CliOptions *opts, const char *fmt, ...);

/* True when mutating/read commands should route through the WinTune service. */
int wt_cli_should_route_via_service(const WT_CliOptions *opts);

/* Configure JSON writer global style from CLI flags before emitting documents. */
void wt_cli_configure_json_output(const WT_CliOptions *opts);

#endif /* WINTUNE_CLI_H */
