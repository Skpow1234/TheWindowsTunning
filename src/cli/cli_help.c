#include "cli/cli_help.h"

#include <string.h>
#include <wchar.h>

typedef struct WT_CliHelpEntry {
    const wchar_t *name;
    const char *brief;   /* one-line list text for wintune help */
    const char *summary;
    const char *mutates; /* "no", "yes", or "subcommands" */
    const char *admin;   /* "no", "yes", or "subcommands" (Phase 124) */
    const char *usage;
    const char *flags;
    const char *exits; /* command-specific notes; common codes always listed */
} WT_CliHelpEntry;

static const WT_CliHelpEntry g_help[] = {
    {
        L"scan",
        "Run a full local performance scan",
        "Full local performance scan (CPU, memory, disk, GPU, power, …).",
        "no",
        "no",
        "wintune scan [--json] [--samples N] [--interval MS] [--no-recommendations]",
        "  --samples N / --interval MS   Multi-sample window\n"
        "  --no-recommendations          Omit recommendation section\n"
        "  --json / --compact-json / --output PATH\n"
        "  --via-service                 Route through local WinTune service\n"
        "  --schema-version 2",
        "0 ok; 2 usage; 11 access_denied (rare); 20 error"
    },
    {
        L"top",
        "Show process usage (--page walks the full list)",
        "Process usage snapshot or watch mode. --page walks the full list.",
        "no",
        "no",
        "wintune top [--sort cpu|memory|disk|network] [--limit N] [--page N]\n"
        "            [--watch] [--json] [--ndjson] [--include-network]",
        "  --sort KEY          cpu|memory|disk|network|name\n"
        "  --limit N           Cap rows (default top-K)\n"
        "  --page N / --page-size N   Full-list paging (max 32)\n"
        "  --watch / --interval / --duration\n"
        "  --include-network   Per-process TCP/UDP rates (extra cost)\n"
        "  --json / --ndjson   --ndjson implies --json (one doc per refresh)",
        "0 ok; 2 usage; 12 not_found (page past end); 20 error"
    },
    {
        L"tui",
        "Live terminal dashboard (read-only)",
        "Live terminal dashboard. Read-only; never applies changes.",
        "no",
        "no",
        "wintune tui [--theme NAME] [--frames N] [--include-network]",
        "  --theme default|compact|mono|high-contrast|ssh\n"
        "  --frames N          Smoke: render N frames then quit\n"
        "  --include-network / --safe-terminal / --no-color / --no-unicode",
        "0 ok; 2 usage; 13 not_supported (non-interactive); 20 error"
    },
    {
        L"doctor",
        "scan + recommend + summary (+ optional next apply)",
        "Scan + recommend + summary + guided plan. Default is read-only.",
        "subcommands",
        "subcommands",
        "wintune doctor [--plan] [--json] [--samples N] [--interval MS]\n"
        "               [--fail-on high|critical]\n"
        "wintune doctor --plan --next [--yes] [--dry-run]",
        "  --plan              Focus on sequenced checklist\n"
        "  --next              Apply first reversible plan step only\n"
        "  --yes / --dry-run   Confirm or preview for --next\n"
        "  --fail-on high|critical  Exit 15 when severity matches (read-only)\n"
        "  --json / --samples / --interval / --via-service",
        "0 ok; 2 usage; 10 cancelled; 12 not_found; 13 not_supported;\n"
        "15 threshold (--fail-on); 20 error\n"
        "Default/plan: read-only. --plan --next: one allow-listed apply."
    },
    {
        L"recommend",
        "Generate recommendations without applying them",
        "Generate recommendations without applying them. "
        "Omits ids currently snoozed (see wintune snooze).",
        "no",
        "no",
        "wintune recommend [--json] [--samples N] [--interval MS]",
        "  --json / --samples / --interval / --output PATH",
        "0 ok; 2 usage; 20 error"
    },
    {
        L"report",
        "Write a local performance report",
        "Write a local performance report file.",
        "no",
        "no",
        "wintune report [--format text|json] [--output PATH]",
        "  --format text|json\n"
        "  --output PATH       Destination file\n"
        "  --samples / --interval",
        "0 ok; 2 usage; 20 error (writes a local file only; no system change)"
    },
    {
        L"startup",
        "Show startup entries; optional disable/delay",
        "List startup entries; optional disable/delay (confirm required).",
        "subcommands",
        "subcommands",
        "wintune startup [--json] [--measured] [--include-tasks]\n"
        "wintune startup disable|enable|delay <id> [--seconds N] [--yes]",
        "  --measured / --include-services / --include-tasks / --json\n"
        "  disable|enable|delay <id>   Mutating (confirm / --yes / --dry-run)\n"
        "  delay-plan [apply]          Staggered preview; apply = one batch confirm",
        "0 ok; 2 usage; 10 cancelled; 11 access_denied; 12 not_found; 20 error\n"
        "List/measured: read-only. disable/enable/delay/delay-plan apply: mutate."
    },
    {
        L"tasks",
        "Scheduled tasks (list / delay / disable)",
        "Scheduled tasks (logon/boot). Delay/disable are mutating.",
        "subcommands",
        "subcommands",
        "wintune tasks list [--json] [--logon] [--measured]\n"
        "wintune tasks delay|disable <id> [--seconds N] [--yes]",
        "  list                Read-only inventory\n"
        "  --logon / --measured / --json\n"
        "  delay|disable       Mutating (confirm / --yes / --dry-run)",
        "0 ok; 2 usage; 10 cancelled; 11 access_denied; 12 not_found; 20 error"
    },
    {
        L"updates",
        "Windows Update and reboot readiness",
        "Windows Update and reboot readiness. Read-only.",
        "no",
        "no",
        "wintune updates [--json]",
        "  --json",
        "0 ok; 2 usage; 11 access_denied; 20 error"
    },
    {
        L"blockers",
        "Apps/files blocking restart or updates",
        "Apps/files blocking restart or updates (Restart Manager). Read-only.",
        "no",
        "no",
        "wintune blockers [--json]",
        "  --json",
        "0 ok; 2 usage; 20 error"
    },
    {
        L"storage",
        "Storage reliability / failure-prediction",
        "Storage reliability / NVMe health hints. Read-only.",
        "no",
        "no",
        "wintune storage [--json]",
        "  --json",
        "0 ok; 2 usage; 20 error"
    },
    {
        L"reliability",
        "Recent crashes / unexpected shutdowns",
        "Recent crashes / unexpected shutdowns (WER signals). Read-only.",
        "no",
        "no",
        "wintune reliability [--json]",
        "  --json",
        "0 ok; 2 usage; 20 error"
    },
    {
        L"memory",
        "Physical RAM, commit charge, hard-fault rate",
        "Physical RAM, commit, standby/modified lists, hard faults. Read-only.",
        "no",
        "no",
        "wintune memory [--json]",
        "  --json",
        "0 ok; 2 usage; 20 error"
    },
    {
        L"maintenance",
        "Correlate high load with Defender/WU tasks",
        "Correlate high load with Defender/WU/optimize tasks. Read-only.",
        "no",
        "no",
        "wintune maintenance [--json] [--samples N] [--interval MS]",
        "  --json / --samples / --interval",
        "0 ok; 2 usage; 20 error"
    },
    {
        L"apps",
        "Uninstall advisor (read-only guidance)",
        "Uninstall advisor (ARP / winget guidance). Never uninstalls.",
        "no",
        "no",
        "wintune apps [--json] [--large]",
        "  --large             Include large installs\n"
        "  --json",
        "0 ok; 2 usage; 20 error"
    },
    {
        L"boot",
        "Boot/login analysis (arm/disarm can mutate)",
        "Boot/login analysis from event log / ETL (read-only analyze; arm mutates).",
        "subcommands",
        "subcommands",
        "wintune boot analyze|status [--json]\n"
        "wintune boot arm|disarm",
        "  analyze / status    Read-only\n"
        "  arm / disarm        Mutates Autologger session state\n"
        "  --json",
        "0 ok; 2 usage; 11 access_denied; 12 not_found (no channel); 20 error"
    },
    {
        L"services",
        "Show service status and startup type",
        "List Windows services (SCM). Read-only.",
        "no",
        "no",
        "wintune services [--json] [--running] [--auto] [--stopped] [--failed]",
        "  --running / --auto / --stopped / --failed\n"
        "  --json",
        "0 ok; 2 usage; 20 error"
    },
    {
        L"power",
        "Show power plan; optional --set / --set-mode",
        "Show power plan; --set changes plan; --set-mode changes Win11 slider.",
        "subcommands",
        "subcommands",
        "wintune power [--json]\n"
        "wintune power --set balanced|performance|saver [--yes] [--dry-run]\n"
        "wintune power --set-mode best_performance|balanced|... [--yes] [--dry-run]",
        "  (default)           Read-only plan + rates + mode\n"
        "  --set <plan>        Mutating classic power plan\n"
        "  --set-mode <mode>   Mutating Windows 11 power-mode slider\n"
        "  --yes / --dry-run / --json",
        "0 ok; 2 usage; 10 cancelled; 13 not_supported; 20 error"
    },
    {
        L"apply",
        "Apply a specific allow-listed recommendation",
        "Apply one allow-listed recommendation by id (confirm or --yes).",
        "yes",
        "yes",
        "wintune apply <ID> [target] [--yes] [--dry-run] [--json]",
        "  <ID>                e.g. WT-POWER-001, WT-STARTUP-001/002\n"
        "  target              Required for startup/task applies (no guessing)\n"
        "  --yes               Confirm without prompt\n"
        "  --dry-run/--preview Preview only\n"
        "  --via-service / --json / --json-errors",
        "0 ok; 2 usage; 10 cancelled; 11 access_denied; 12 not_found;\n"
        "13 not_supported (advisory/blocked); 20 error"
    },
    {
        L"rollback",
        "List or apply local rollback records",
        "List or apply local rollback records from prior applies.",
        "subcommands",
        "subcommands",
        "wintune rollback list [--json]\n"
        "wintune rollback apply <id> [--yes]\n"
        "wintune rollback last [--yes]",
        "  list                Read-only\n"
        "  apply <id>          Mutating restore\n"
        "  last                Mutating restore of newest record",
        "0 ok; 2 usage; 10 cancelled; 12 not_found; 13 not_supported; 20 error"
    },
    {
        L"snooze",
        "Hide a recommendation id locally for N days",
        "Store a recommendation id in a local snooze file so recommend/doctor "
        "hide it until the expiry. No system change.",
        "no",
        "no",
        "wintune snooze <ID> [--days N]\n"
        "wintune snooze list [--json]\n"
        "wintune snooze clear [ID]",
        "  <ID>                Recommendation id (e.g. WT-POWER-001)\n"
        "  --days N            Duration (default 7, max 365)\n"
        "  list                Show active snoozes\n"
        "  clear [ID]          Clear one id, or all when omitted\n"
        "  --json",
        "0 ok; 2 usage; 20 error\n"
        "Local file only (%LOCALAPPDATA%\\\\WinTune\\\\snooze.json)."
    },
    {
        L"history",
        "List saved local scan history / new findings",
        "List scans under %LOCALAPPDATA%\\WinTune\\history, or show new "
        "recommendation ids since the previous scan.",
        "no",
        "no",
        "wintune history list [--json]\n"
        "wintune history new [--json]",
        "  list                Saved scan files\n"
        "  new                 Recommendation ids new vs previous scan\n"
        "  --json / --samples / --interval",
        "0 ok; 2 usage; 20 error"
    },
    {
        L"baseline",
        "Save or diff against a local baseline scan",
        "Save a baseline JSON locally, or diff the latest history scan against it.",
        "no",
        "no",
        "wintune baseline save\n"
        "wintune baseline diff [--json]",
        "  save                Write baseline.json from a fresh scan\n"
        "  diff                Compare baseline → latest history\n"
        "  --json / --samples / --interval",
        "0 ok; 2 usage; 12 not_found; 20 error"
    },
    {
        L"diff",
        "Diff two local JSON report files",
        "Compare metrics and recommendation ids between two JSON reports.",
        "no",
        "no",
        "wintune diff <a.json> <b.json> [--json]",
        "  --json",
        "0 ok; 2 usage; 12 not_found; 20 error"
    },
    {
        L"retention",
        "Expire old history and rollback files",
        "Delete history/rollback JSON older than N days (local only).",
        "no",
        "no",
        "wintune retention [--days N] [--json]",
        "  --days N            Age threshold (default: history 30d, rollback 90d)\n"
        "  --json",
        "0 ok; 2 usage; 20 error"
    },
    {
        L"service",
        "Install/manage the WinTune background agent",
        "Install/manage the local WinTune Windows service.",
        "subcommands",
        "subcommands",
        "wintune service status|repair|install|uninstall|start|stop [--json]",
        "  status              Read-only (cache age, no self-apply)\n"
        "  repair              Check path/state/pipe; update ImagePath if moved\n"
        "  install/uninstall/start/stop   Mutating (admin)\n"
        "  --auto-start / --account / --profile / --pipe-acl / --json\n"
        "  --yes / --dry-run   repair path update confirm / diagnose-only",
        "0 ok; 2 usage; 11 access_denied; 12 not_found; 20 error\n"
        "Uninstall removes service + ProgramData ACL/policy; leaves rollback."
    },
    {
        L"tray",
        "System tray icon (read-only by default)",
        "System tray icon (native Win32). Read-only by default.",
        "no",
        "no",
        "wintune tray",
        "  (interactive; no mutating actions from the tray)",
        "0 ok; 13 not_supported (non-interactive); 20 error"
    },
    {
        L"fleet",
        "Pack / diff multi-host JSON reports (local ZIP only)",
        "Pack schema-2 JSON reports into a local ZIP (+ host CSV), or diff two packs. No upload.",
        "no",
        "no",
        "wintune fleet pack --input DIR [--output PATH] [--redact]",
        "  pack --input DIR    Required input directory (schema 2 reports)\n"
        "  --output PATH       ZIP path (default fleet-pack.zip)\n"
        "  --redact            Blank hostname/username in packed copies\n"
        "  --include-history   Also pack local history JSON\n"
        "  diff --input A.zip --output B.zip\n"
        "                      Hosts whose high findings changed",
        "0 ok; 2 usage; 12 not_found; 20 error (local only; no upload)"
    },
    {
        L"checksum",
        "Verify a download against its .sha256 sidecar",
        "Hash a release zip and compare to the adjacent .sha256 sidecar (or --sidecar).",
        "no",
        "no",
        "wintune checksum FILE.zip [--sidecar PATH]",
        "  FILE.zip            Downloaded archive\n"
        "  --sidecar PATH      Optional sidecar (default FILE.zip.sha256)",
        "0 match; 12 missing; 20 mismatch"
    },
    {
        L"check-update",
        "Opt-in check for a newer GitHub release",
        "Queries GitHub releases/latest only. Off unless invoked; sends no machine data. Never used by scan/doctor/service.",
        "no",
        "no",
        "wintune check-update [--json]",
        "  (no flags required; network only when you run this command)",
        "0 ok; 12 not_found; 20 network/error"
    },
    {
        L"commands",
        "List commands as JSON (name / mutates / admin)",
        "Emit a machine-readable inventory of CLI commands.",
        "no",
        "no",
        "wintune commands --json",
        "  --json / --ndjson   Required for structured output (text = help overview)",
        "0 ok"
    },
    {
        L"version",
        "Show version information",
        "Show WinTune version, build, compiler, and arch.",
        "no",
        "no",
        "wintune version [--verbose] [--log-file PATH]",
        "  --verbose / --log-file PATH",
        "0 ok"
    },
    {
        L"help",
        "Show this help (help <command> for details)",
        "Show general usage or detailed help for one command.",
        "no",
        "no",
        "wintune help\n"
        "wintune help <command>\n"
        "wintune <command> --help",
        "  <command>           One of the commands listed by wintune help",
        "0 ok; 2 usage (unknown command topic)"
    },
};

static int wt_cli_help_is_mutating(const WT_CliHelpEntry *e)
{
    if (e == NULL || e->mutates == NULL) {
        return 0;
    }
    return strcmp(e->mutates, "no") != 0;
}

static void wt_cli_help_print_common_exits(FILE *out)
{
    fputs(
        "Common exit codes:\n"
        "  0  ok                 Success\n"
        "  2  usage              Invalid arguments\n"
        "  10 cancelled          User declined confirmation\n"
        "  11 access_denied      Admin / privilege required\n"
        "  12 not_found          Missing resource\n"
        "  13 not_supported      Blocked, advisory, or unsuitable session\n"
        "  14 timeout            Operation timed out\n"
        "  15 threshold          --fail-on severity matched\n"
        "  20 error              General failure\n"
        "  21 not_implemented    Reserved\n",
        out);
}

int wt_cli_help_print_commands_json(FILE *out)
{
    size_t i;
    size_t n;
    if (out == NULL) {
        return 2;
    }
    n = sizeof(g_help) / sizeof(g_help[0]);
    fputs("{\n  \"schema_version\": \"2.0.0\",\n  \"document\": \"commands\",\n"
          "  \"commands\": [\n", out);
    for (i = 0; i < n; ++i) {
        fprintf(out,
                "    {\"name\":\"%ls\",\"mutates\":\"%s\",\"admin\":\"%s\"}%s\n",
                g_help[i].name, g_help[i].mutates,
                g_help[i].admin != NULL ? g_help[i].admin : "no",
                (i + 1 < n) ? "," : "");
    }
    fputs("  ]\n}\n", out);
    return 0;
}

void wt_cli_help_print_overview(FILE *out)
{
    size_t i;
    if (out == NULL) {
        return;
    }

    fputs("Read-only commands:\n", out);
    for (i = 0; i < sizeof(g_help) / sizeof(g_help[0]); ++i) {
        if (!wt_cli_help_is_mutating(&g_help[i])) {
            fprintf(out, "  %-12ls %s\n", g_help[i].name, g_help[i].brief);
        }
    }

    fputs("\nCommands that can change the system:\n", out);
    for (i = 0; i < sizeof(g_help) / sizeof(g_help[0]); ++i) {
        if (wt_cli_help_is_mutating(&g_help[i])) {
            fprintf(out, "  %-12ls %s", g_help[i].name, g_help[i].brief);
            if (strcmp(g_help[i].mutates, "subcommands") == 0) {
                fputs(" (some subcommands)", out);
            }
            fputc('\n', out);
        }
    }

    fputs("\nRun 'wintune help <command>' for flags, exits, and mutate detail.\n",
          out);
}

int wt_cli_help_topic_known(const wchar_t *topic)
{
    size_t i;
    if (topic == NULL || topic[0] == L'\0') {
        return 0;
    }
    for (i = 0; i < sizeof(g_help) / sizeof(g_help[0]); ++i) {
        if (_wcsicmp(topic, g_help[i].name) == 0) {
            return 1;
        }
    }
    return 0;
}

int wt_cli_help_print_command(FILE *out, const wchar_t *topic)
{
    size_t i;
    const WT_CliHelpEntry *e = NULL;

    if (out == NULL) {
        return 2;
    }
    if (topic == NULL || topic[0] == L'\0') {
        return 2;
    }
    for (i = 0; i < sizeof(g_help) / sizeof(g_help[0]); ++i) {
        if (_wcsicmp(topic, g_help[i].name) == 0) {
            e = &g_help[i];
            break;
        }
    }
    if (e == NULL) {
        fwprintf(stderr, L"wintune: unknown help topic '%ls'\n", topic);
        fputs("Run 'wintune help' to see available commands.\n", stderr);
        return 2;
    }

    fprintf(out, "wintune %ls\n", e->name);
    fprintf(out, "%s\n\n", e->summary);
    fprintf(out, "Mutates system: %s\n", e->mutates);
    fprintf(out, "Admin required: %s\n\n",
            e->admin != NULL ? e->admin : "no");
    fputs("Usage:\n", out);
    fprintf(out, "  %s\n\n", e->usage);
    fputs("Flags:\n", out);
    fprintf(out, "%s\n\n", e->flags);
    fputs("Exit codes:\n", out);
    fprintf(out, "  %s\n\n", e->exits);
    wt_cli_help_print_common_exits(out);
    fputs("\nSee docs/cli.md for full details.\n", out);
    return 0;
}

