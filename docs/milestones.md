# WinTune milestones 54–157

Phases 0–114 are done (except 115). See [`roadmap.md`](roadmap.md).
Phases 115–120 and 123–157 are **Planned**. Phases 121–122 (hygiene) are **Done**.

`scan` and unpaged `top` keep a top-K process cap of 32. `top --page` walks
the full list. Seven recommendation ids can be applied, and the rest are
advisory. The Windows service stays local.

**Never, for every phase in this file:**

- Disable Microsoft Defender, Windows Update, the firewall, UAC, or BitLocker.
- Delete user files, clean the registry, or uninstall software automatically.
- Upload a report, add telemetry, or phone home. Phase 157 is the only
  exception, and it is off by default: an opt-in version check that sends no
  machine data.
- Apply a change from the TUI. The dashboard stays read-only.
- Add a kernel driver, inject into a process, or hook APIs.

---

## Measure (54–73)

### Phase 54 — Full process list

**Status:** Done

**Deliver:** Page the full process list. `scan` and `top` keep a top-K cap of 32.
`wintune top --page <n>` walks every enumerated process. `--page-size` defaults
to 32 and cannot exceed 32. `scan` still stores at most 32 processes.

### Phase 55 — Process identity

**Status:** Done

**Deliver:** Show parent PID, session, and integrity level on each process row.
`parent_pid` comes from ToolHelp. `session_id` is null when Windows will not
report the session. `integrity` is `unknown` when the process token cannot be
opened. Nothing here changes a token or a process.

### Phase 56 — Hung processes

**Status:** Done

**Deliver:** Detect hung processes with the official wait-chain API. Read-only.
`GetThreadWaitChain` runs only on the rows `top` and `scan` already return.
`hung` is a `SendMessage` block or a deadlock cycle. Ordinary waits are not
hangs. WinTune does not end the process.

### Phase 57 — Per-process GPU

**Status:** Done

**Deliver:** Add per-process GPU engine time next to the existing adapter inventory.
Each hardware adapter lists up to 8 processes. `engine_percent` is the sum of
that process's `\GPU Engine(*)\Utilization Percentage` instances on that
adapter during the sample, clamped to 100. Read-only.

### Phase 58 — UDP rates

**Status:** Done

**Deliver:** Sample UDP byte rates beside the TCP EStats already collected.
`--include-network` (and `--sort network`) starts a short real-time
Microsoft-Windows-TCPIP trace for summary events 1169 (send bytes) and 1170
(deliver bytes) during the same window as TCP Extended Stats. JSON adds
`udp_recv_bytes_per_sec` and `udp_send_bytes_per_sec` (null when the trace
did not start). Text tables add UDP R / UDP W. Addresses and payloads are
not stored. The trace needs an administrator; without one, TCP rates still
work and the UDP fields stay null. A process with no summary events in the
window is 0, not null.

### Phase 59 — Disk latency

**Status:** Done

**Deliver:** Report disk latency percentiles beside active percent and queue
length. The same PDH window reads `\PhysicalDisk(_Total)\Avg. Disk sec/Read`
and `Avg. Disk sec/Write`, and the matching `LogicalDisk` counters per fixed
volume. Values are milliseconds. `read_latency_ms_p50` / `p95` and
`write_latency_ms_p50` / `p95` are nearest-rank percentiles of those sample
windows. Each window is already an average, so this is not a per-I/O
histogram. One sample makes p50 and p95 the same number. A missing counter
is JSON null. Read-only.

### Phase 60 — Storage sensors

**Status:** Done

**Deliver:** Read storage temperature and SMART health where the public API
allows it. `StorageDeviceTemperatureProperty` supplies Celsius, plus the
warning and critical thresholds when the device reports them.
`StorageDeviceProtocolSpecificProperty` reads NVMe health log page 02h:
spare percent, spare threshold, percentage used, and the critical-warning
byte. Temperature falls back to that log when the property is absent.
SATA drives that do not implement the log keep those fields null. WinTune
does not send ATA passthrough and does not change thresholds. A predicted
failure stays `degraded`. A crossed temperature or NVMe threshold is
`warning` and can raise advisory `WT-DISK-006`. Read-only.

### Phase 61 — Power mode

**Status:** Done

**Deliver:** Record the Windows 11 power mode and battery drain rate. Do not
change them yet. `PowerGetUserConfiguredACPowerMode` and
`PowerGetUserConfiguredDCPowerMode` supply the slider for AC and battery
(`best_efficiency`, `balanced`, `better_performance`, `best_performance`).
The lookup is resolved at runtime, so a Windows 10 build leaves the fields
null. The signed battery rate from `SYSTEM_BATTERY_STATE` is shown whenever
it is measured, as a discharge or a charge. `wintune power --set` still
changes only an existing power plan. The power mode is not written.

### Phase 62 — Memory lists

**Status:** Done

**Deliver:** Expose memory compression, standby, and modified-page sizes.
Standby is the sum of the three public cache counters (reserve, normal
priority, and core). Modified is `\Memory\Modified Page List Bytes`.
Compression is `\Process(Memory Compression)\Working Set`, the compressed
store’s physical size. A missing counter leaves that JSON field null.
Read-only. WinTune does not empty working sets.

### Phase 63 — Handle and GDI counts

**Status:** Done

**Deliver:** Add handle count and GDI count to the top-process table.
`GetProcessHandleCount` and `GetGuiResources(GR_GDIOBJECTS)` run on the
process handle already opened for memory counters. A failed read is `-` in
text and JSON null. Zero is a real count. Read-only. WinTune does not close
handles or GDI objects.

### Phase 64 — DPC and interrupts

**Status:** Done

**Deliver:** Name the loudest DPC or interrupt source when CPU is high and
user processes are quiet. DPC time and interrupt time come from the same
PDH window as total CPU. A short real-time kernel trace
(`EVENT_TRACE_FLAG_DPC`, `EVENT_TRACE_FLAG_INTERRUPT`, and image load) runs
only when total CPU is at least 50%, DPC plus interrupt time is at least
10%, and user processes stay under 15% each and 25% combined. The result is
a file name such as `ndis.sys`, plus `dpc` or `interrupt`. JSON
`kernel_source` is null otherwise, including when the trace needs an
administrator. Read-only. No driver is installed.

### Phase 65 — Displays

**Status:** Done

**Deliver:** Inventory monitors, refresh rate, and HDR state as display
readiness. `QueryDisplayConfig` lists each active path. Refresh comes from
the path rational. HDR is the advanced-color supported and enabled bits from
`DISPLAYCONFIG_DEVICE_INFO_GET_ADVANCED_COLOR_INFO`. A missing value is JSON
null. If the display-config query fails, the inventory falls back to
`EnumDisplayDevices` and `EnumDisplaySettings` without an HDR claim.
Read-only. WinTune does not change the display mode or HDR.

### Phase 66 — Audio endpoints

**Status:** Done

**Deliver:** Flag exclusive-mode audio endpoints as a latency hint. Active
render and capture endpoints are listed from the MMDevice enumerator. Each
one is probed with a shared-mode `IAudioClient::Initialize` that is never
started. `AUDCLNT_E_DEVICE_IN_USE` means another client holds the endpoint
in exclusive mode. `AUDCLNT_E_EXCLUSIVE_MODE_ONLY` means the endpoint is
exclusive-only. Either case sets `exclusive` and can emit advisory
`WT-AUDIO-001`. A probe that does not answer is JSON null. WinTune does not
change the device, its format, or its exclusive-mode policy.

### Phase 67 — Search indexer

**Status:** Done

**Deliver:** Report Search indexer backlog without offering to disable Search.
The SystemIndex catalog is read through `ISearchCatalogManager`: catalog
status, indexed item count, and the three `NumberOfItemsToIndex` queues.
`backlog_items` is their sum. A missing value is JSON null. Advisory
`WT-SEARCH-001` fires for a full crawl, catalog recovery, or a backlog of
at least 100 items. The action is to wait or narrow indexed locations.
WinTune does not reset the catalog, reindex, or disable the WSearch service.

### Phase 68 — Defender status

**Status:** Done

**Deliver:** Show Defender real-time status as a fact. Never add a disable
action. `MSFT_MpComputerStatus` is read through WMI. `realtime_protection`
is the real-time protection flag. Antivirus, the antimalware service, and
signature age are included when those properties are present. A missing
value is JSON null. There is no recommendation id and no apply action.
WinTune does not change Defender.

### Phase 69 — Per-adapter network

**Status:** Done

**Deliver:** Split network throughput by adapter, including VPN and virtual
switches. `GetIfTable2` lists operational adapters. VPN covers tunnel, PPP,
and proprietary virtual interfaces. Virtual switches cover Hyper-V
`vEthernet` and non-hardware Ethernet. Loopback and pure filter interfaces
are left out. Each row has `kind` and receive/send bytes per second. A
missing rate is JSON null. The machine total is the sum of those adapters.
WinTune does not change network settings.

### Phase 70 — Short-lived processes

**Status:** Done

**Deliver:** Track short-lived processes across the sample window so they are
not missed. During the existing sample, process snapshots are taken about
every 50 ms (at most 20 times). A process seen in that window and gone at
the end is listed in `short_lived` with its PID, parent PID, and name.
`exited` is true. Processes that are still running stay in the normal top
list. The list is capped at 16. JSON `short_lived` is an empty array when
none exited. WinTune does not end processes.

### Phase 71 — Collector timing

**Status:** Done

**Deliver:** Add a tool self-timing line: how long each collector took.
`timing.collectors` lists `name` and `duration_ms` for os, memory, cpu,
network, disk, disk I/O, power, gpu, audio, search, defender, boot, updates,
and processes. `timing.total_ms` is their sum. A multi-sample scan adds each
collector's time. The pause between samples is not included. Network time is
the two adapter snapshots. CPU, disk I/O, GPU, and process times include
their sample waits. There is no recommendation id. WinTune does not change
what the collectors measure.

### Phase 72 — PDH query reuse

**Status:** Done

**Deliver:** Cache PDH query handles inside one scan instead of opening them
per sample. CPU, memory lists, disk, and GPU Engine queries stay open for
the samples of that scan and close when the scan returns. Each sample still
waits for its own interval, so a rate is not stretched across the pause
between samples. `top`, `top --page`, and the TUI keep their own query
lifetime. There is no recommendation id. WinTune does not change what the
counters measure.

### Phase 73 — Counter catalog

**Status:** Done

**Deliver:** Document every counter, its unit, and the API in [`metrics.md`](metrics.md) from the code.
The catalog lists each PDH path WinTune adds, the counter's unit, and
`PdhAddEnglishCounterW` (or `PdhGetFormattedCounterArrayW` for the GPU
wildcard). Process instances and logical-disk letters match the code.
No new collector and no recommendation id.

---

## Explain (74–83)

### Phase 74 — Numbers in reasons

**Status:** Done

**Deliver:** Put the measured number in every recommendation reason, not only
the prose. Power, memory, disk, storage, reliability, maintenance, CPU, boot,
updates, blockers, startup, tasks, uninstall, GPU, audio, and search reasons
include the measured value that triggered the finding (percent, count, watts,
milliseconds, bytes, or explicit 0/1 flags). No new recommendation id and no
apply change.

### Phase 75 — Confidence in text

**Status:** Done

**Deliver:** Print the confidence basis on the text report, not only inside JSON.
`recommend`, `scan`/`report` recommendation sections, and `doctor --plan` text
and JSON all surface `confidence_basis` when set. Every recommendation path
fills a non-empty basis (measured metric helper or explicit string). Doctor plan
steps copy the same basis from the underlying recommendation.

### Phase 76 — Doctor groups

**Status:** Done

**Deliver:** Group doctor output into measured, advisory, and applyable.
The guided plan sorts and prints three sections: measured findings (sample /
sensor / boot measurements that stay review-only), advisory (state guidance
such as updates and blockers), and applyable with confirmation (the six apply
ids). Each step carries a `group` field; plan JSON exposes `measured_count`,
`advisory_count`, and `applyable_count`. Doctor text summary uses the same
counts. Applyable wins when a finding also has measured impact.

### Phase 77 — Next command

**Status:** Done

**Deliver:** Name the single next command at the end of `doctor`.
The guided plan ends with a **Next command** section. Selection prefers the
first applyable step; if none, the first measured/advisory step. Text prints
the command (or `none`); `doctor --plan --json` exposes `next_command`,
`next_rec_id`, and `next_applyable`. Plain doctor/`--plan` never runs that
command; Phase 87 adds opt-in `doctor --plan --next`.

### Phase 78 — Duplicate startup

**Status:** Done

**Deliver:** Suppress duplicate startup findings when the same binary is Run, folder, and task.
`WT-STARTUP-002` collapses Run/RunOnce/Startup-folder entries that resolve to
the same image path (case-insensitive) into one finding, preferring Run over
folder on ties, and notes extra locations in the reason. `WT-TASK-001` skips a
logon task whose image matches that startup finding. Helpers:
`wt_identity_image_key` / `wt_identity_same_image`.

### Phase 79 — Publisher on findings

**Status:** Done

**Deliver:** Attach publisher and signature to startup and task recommendations.
`WT-STARTUP-002` and `WT-TASK-001` set `publisher` / `signature` on the
recommendation (JSON + text lines) and include a calm `Publisher "…" (signed|…)`
clause in the reason. Task findings resolve identity from the task command.
Unsigned alone is never treated as malware.

### Phase 80 — Why confidence is low

**Status:** Done

**Deliver:** Explain a low score: one sample, missing boot log, or access denied.
When `confidence_percent` is at or below 70, `confidence_basis` appends
`(low: one sample|missing boot log|access denied)`. Scan stores `boot_result`
so access denied vs missing log can be distinguished. Startup/task findings
without measured delay note the same boot causes in their confidence basis.

### Phase 81 — Command help

**Status:** Done

**Deliver:** Add `wintune help <command>` with flags, exit codes, and whether it mutates.
`wintune help <command>` and `wintune <command> --help` print summary, mutate
status (`no` / `yes` / `subcommands`), usage, flags, command-specific exits, and
the common exit-code table. Unknown topics exit 2. Plain `wintune help` stays
the command list.

### Phase 82 — Help sections

**Status:** Done

**Deliver:** Split `wintune help` into read-only commands and commands that change the system.

### Phase 83 — Error next step

**Status:** Done

**Deliver:** Include the Win32 or PDH code plus the next step in every error.

---

## Apply (84–97)

### Phase 84 — Apply startup impact

**Status:** Done

**Deliver:** Route `WT-STARTUP-001` through the existing StartupApproved disable path.

### Phase 85 — Apply startup delay

**Status:** Done

**Deliver:** Route `WT-STARTUP-002` through the existing delay path.

### Phase 86 — Delay-plan batch

**Status:** Done

**Deliver:** Apply a startup delay-plan as one confirmed batch, still one entry at a time inside.

### Phase 87 — Doctor next step

**Status:** Done

**Deliver:** Add `wintune doctor --plan --next` to apply only the first reversible step.
`--next` requires `--plan`. It selects the first applyable plan step with
rollback, parses its `wintune apply …` action, and runs that single apply
(confirm / `--yes` / `--dry-run`). Review-only next commands are refused.

### Phase 88 — Startup confirm detail

**Status:** Done

**Deliver:** Show publisher, path, and measured impact in the startup confirm prompt.
Disable/enable/delay confirms (and startup dry-run previews) include publisher
(with origin), path, and measured login impact when boot correlation is
available; otherwise a calm unavailable / impact-score fallback.

### Phase 89 — Service dependents

**Status:** Done

**Deliver:** Refuse a service restart when stopping it would stop dependents.
`services restart` queries active dependents via the SCM; if stopping the
target would also stop others, restart is refused (`not_supported`) with a
short dependent name sample. Already-stopped services skip the check (start
only).

### Phase 90 — Rollback last

**Status:** Done

**Deliver:** Add `wintune rollback last` for the newest record.
Resolves the lexicographically greatest time-based rollback id and runs the
same confirmed apply path as `rollback apply <id>`.

### Phase 91 — Power mode change

**Status:** Done

**Deliver:** Write a reversible power-mode change, separate from the classic power scheme.
`power --set-mode` / `apply WT-POWER-MODE-001|002` call
`PowerSetUserConfiguredAC/DCPowerMode` for the current source only, with
`power_mode_change` rollback (`AC|guid` / `DC|guid`). Windows 10 returns
`not_supported`.

### Phase 92 — Snooze a finding

**Status:** Done

**Deliver:** Let the user snooze one recommendation id in a local file. No system change.
`wintune snooze <ID> [--days N]` writes `%LOCALAPPDATA%\WinTune\snooze.json`.
`recommend` / `doctor` omit active snoozed ids. `snooze list` / `snooze clear`
manage the file only — no apply, no registry, no service change.

### Phase 93 — Dry-run JSON

**Status:** Done

**Deliver:** Emit the dry-run payload as JSON, including the rollback body.
`apply` / `startup` / `power` / `doctor --plan --next` with `--dry-run --json`
emit a nested `rollback` object matching the on-disk record fields
(`action_id`, `action_type`, `description`, `previous_value`, `new_value`).
`id`, `timestamp_utc`, and `rollback_command` stay `null` until a real apply.
Blocked or non-rollbackable previews emit `"rollback": null`.

### Phase 94 — Advisory stay advisory

**Status:** Done

**Deliver:** Keep memory, disk, CPU, boot, update, and uninstall recommendations advisory.
Prefix-locked families (`WT-MEMORY-`, `WT-DISK-`, `WT-CPU-`, `WT-BOOT-`,
`WT-UPDATE-`, `WT-UNINSTALL-`) always refuse apply (even with `--yes`), and win
over the apply map. Covered by `test_safety_regression`.

### Phase 95 — Safety regression test

**Status:** Done

**Deliver:** Test that `--yes` still cannot disable Defender, Windows Update, or the firewall.
`test_safety_regression` asserts `services restart` refuses `WinDefend`,
`wuauserv`, `MpsSvc`, `BFE`, and `WdNisSvc` with assume-yes, and that no
disable-Defender/WU/firewall apply ids exist.

### Phase 96 — Confirmation record

**Status:** Done

**Deliver:** Record who confirmed an action: interactive user or `--yes`.
Rollback JSON includes `confirmed_by` (`interactive` or `--yes`). Batch delay
plans lock the source so per-item skip-prompts do not rewrite it.

### Phase 97 — Missing apply target

**Status:** Done

**Deliver:** Fail `apply` when the target id is missing instead of guessing the first startup entry.
Startup/task apply kinds require an explicit target id (`WT_ERR_INVALID_ARGUMENT`,
"no guessing"). Locked by `test_safety_regression`.

---

## History (98–105, 114)

### Phase 98 — Scan history

**Status:** Done

**Deliver:** Store the last N scan reports under `%LOCALAPPDATA%\WinTune\history`.
`scan` / `doctor` / `report` / `baseline save` write timestamped JSON (keep 30).

### Phase 99 — Baseline

**Status:** Done

**Deliver:** Add `wintune baseline save` and `wintune baseline diff`.

### Phase 100 — Report diff

**Status:** Done

**Deliver:** Add `wintune diff` for two JSON report files.

### Phase 101 — New findings

**Status:** Done

**Deliver:** Show which recommendation ids are new since the previous scan.
`wintune history new`.

### Phase 102 — Boot duration chart

**Status:** Done

**Deliver:** Chart boot duration from the cold and warm history already collected.

### Phase 103 — Retention

**Status:** Done

**Deliver:** Expire history and rollback files with a documented retention command.
`wintune retention [--days N]` (defaults 30d history / 90d rollback).

### Phase 104 — Text trend line

**Status:** Done

**Deliver:** Put a one-line trend in the text report: CPU, memory, disk versus last scan.

### Phase 105 — History in a fleet pack

**Status:** Done

**Deliver:** Let `fleet pack` include the history folder when the user passes a flag.
`--include-history` packs `history/*.json` into the ZIP.

### Phase 114 — TUI error log

**Status:** Done

**Deliver:** Write a local session log when the TUI exits on an error.
`%LOCALAPPDATA%\WinTune\tui-error-*.log`.

---

## TUI (106–113, 115)

### Phase 106 — Sort processes

**Status:** Done

**Deliver:** Sort the process table by CPU, memory, disk, or name.
`t` cycle includes name; key `5` / `--sort name`.

### Phase 107 — Filter processes

**Status:** Done

**Deliver:** Filter the process table by a typed substring.
`/` then type + Enter (Esc clears).

### Phase 108 — Pause refresh

**Status:** Done

**Deliver:** Pause and resume refresh without leaving the dashboard.
Space (already present; documented in help).

### Phase 109 — Recommendation panel

**Status:** Done

**Deliver:** Show the current recommendations in a read-only panel.
`f` view; CLI apply link only.

### Phase 110 — Remember theme

**Status:** Done

**Deliver:** Remember the last theme in a local settings file.
`settings.json`; `v` cycles and saves.

### Phase 111 — Low-update mode

**Status:** Done

**Deliver:** Add a low-update mode that refreshes counters less often over SSH.
`u` toggles ~3s refresh.

### Phase 112 — Copy a row

**Status:** Done

**Deliver:** Copy the selected row as plain text.
`y` copies the scrolled-to process row to the clipboard.

### Phase 113 — Complete key list

**Status:** Done

**Deliver:** List every key in the help overlay, including theme and compare.

### Phase 115 — TUI stays read-only

**Status:** Done

**Deliver:** Keep apply out of the TUI. Link to the CLI command instead.
Recs panel / help: `wintune apply <ID>` only; no TUI apply path.

---

## CLI (116–124)

### Phase 116 — JSON coverage note

**Status:** Done

**Deliver:** Correct the README: JSON already exists beyond `scan`, `top`, `doctor`, and `report`.

### Phase 117 — Fail on severity

**Status:** Done

**Deliver:** Add optional `--fail-on high` so scripts can fail when `doctor` finds high severity.
Also `--fail-on critical`. Exit code **15** (`threshold`).

### Phase 118 — Watch as NDJSON

**Status:** Done

**Deliver:** Stream `top --watch --ndjson` as one JSON document per refresh.
`--ndjson` implies `--json`.

### Phase 119 — Local defaults

**Status:** Done

**Deliver:** Read default samples, interval, and theme from a local config file.
`%LOCALAPPDATA%\WinTune\settings.json` keys: `theme`, `samples`, `interval_ms`.

### Phase 120 — Shell completions

**Status:** Done

**Deliver:** Ship PowerShell and bash completion scripts.
`pack/completions/wintune.ps1` and `wintune.bash` (installed under `completions/`).

### Phase 121 — Dead command branch

**Status:** Done

**Deliver:** Delete the dead "recognized but not implemented" branch or point it at real gaps.

### Phase 122 — Atomic output files

**Status:** Done

**Deliver:** Make `--output` atomic: write a temp file, then replace the destination.

### Phase 123 — Log line format

**Status:** Done

**Deliver:** Document a stable log line format for `--log-file`.
`[<LEVEL>] <message>` in `docs/cli.md`.

### Phase 124 — Command inventory

**Status:** Done

**Deliver:** Add `wintune commands --json` listing name, mutates, and admin.

---

## Service (125–132)

### Phase 125 — Cache age

**Status:** Done

**Deliver:** Show scan-cache age in `wintune service status`.
Text + JSON `last_scan_cached` / `last_scan_age_seconds` (also IPC status).

### Phase 126 — No self-apply

**Status:** Done

**Deliver:** State in status that the service never applies changes by itself.
`applies_changes_automatically: false` / “Self-apply: never”.

### Phase 127 — Policy cannot widen apply

**Status:** Done

**Deliver:** Add a test that a policy profile cannot enable an advisory id.
`test_safety_regression` loops balanced/performance/light/on-demand.

### Phase 128 — ACL denied message

**Status:** Done

**Deliver:** Print the pipe ACL mode when a client gets access denied.
`wt_service_ipc_print_access_denied` loads and prints the current mode.

### Phase 129 — Service repair

**Status:** Done

**Deliver:** Add `wintune service repair` to check binary path, state, and pipe reachability.

### Phase 130 — Moved binary

**Status:** Done

**Deliver:** Update the service binary path when the exe moves.
`repair` (elevated, not `--dry-run`) calls `wt_service_update_binpath`.

### Phase 131 — Uninstall scope

**Status:** Done

**Deliver:** On uninstall, remove the service and the ACL file. Leave rollback unless asked.
Uninstall message documents LOCALAPPDATA rollback/history left in place.

### Phase 132 — Local service log

**Status:** Done

**Deliver:** Write service failures to the local WinTune log, not to a remote endpoint.
`%ProgramData%\WinTune\logs\service.log` opened when the service worker starts.

---

## Boot (133–140)

### Phase 133 — Cold and warm medians

**Status:** Done

**Deliver:** Print cold versus warm medians in `boot analyze`.
`WT_BootHistory.median_cold_ms` / `median_warm_ms` from Event 100 history; text + JSON.

### Phase 134 — Waterfall sort

**Status:** Done

**Deliver:** Sort the driver and service waterfall by duration.
`wt_boot_sort_waterfall` runs after correlation; analyze prints “by duration”.

### Phase 135 — Unsigned boot drivers

**Status:** Done

**Deliver:** Mark unsigned boot drivers as a read-only finding. Do not remove them.
`unsigned_driver` on waterfall rows; advisory `WT-BOOT-003` (never removes drivers).

### Phase 136 — Login versus boot

**Status:** Done

**Deliver:** Separate login delay from firmware and kernel time in the doctor summary.
Scan/doctor text: Kernel/main path vs Login (post-boot).

### Phase 137 — Boot state in the tray

**Status:** Done

**Deliver:** Show boot arm, status, and disarm state in the tray tooltip.
`wt_boot_arm_status` fills tip + status window (armed / capturing / ready / idle).

### Phase 138 — Boot confidence

**Status:** Done

**Deliver:** Use boot history count as the confidence input for `WT-BOOT-001`.
`wt_confidence_compute(WT_CONF_BOOT)` weights `history.count`; emit gated by `should_emit`.

### Phase 139 — Trace session cleanup

**Status:** Done

**Deliver:** Guarantee `boot trace` never leaves a session running after an error.
Stop leftover `WinTuneLogin` before start; `goto cleanup` always stops if started.

### Phase 140 — Elevation hint

**Status:** Done

**Deliver:** Tell the user when the Diagnostic log needs elevation, with the exact command.
Scan/doctor text when `boot_result == ACCESS_DENIED`: `wintune boot analyze` / `--via-service`.

---

## Fleet (141–148)

### Phase 141 — Schema check

**Status:** Done

**Deliver:** Validate each input report against schema 2 before packing.
`wt_fleet_inspect_reports` requires `schema_version` major 2 per `reports/*` file.

### Phase 142 — Mixed schema

**Status:** Done

**Deliver:** Reject a pack that mixes schema 1 and schema 2, and name the file.
Conflict names the offending basename on stderr.

### Phase 143 — Host CSV

**Status:** Done

**Deliver:** Add a CSV host summary next to the zip.
`<zip-stem>.csv` with file, hostname, schema_version, high_count.

### Phase 144 — Redact

**Status:** Done

**Deliver:** Add a redact flag that strips hostname and username from a shared report.
`fleet pack --redact` blanks those keys in packed copies (inputs untouched).

### Phase 145 — Pack diff

**Status:** Done

**Deliver:** Compare two fleet packs and list hosts whose high findings changed.
`wintune fleet diff --input a.zip --output b.zip`.

### Phase 146 — No upload

**Status:** Done

**Deliver:** Keep pack local. Do not add an upload command.
`fleet upload` refused; docs/help state packs never upload.

### Phase 147 — Automation examples

**Status:** Done

**Deliver:** Update the SSH and Ansible examples for schema 2 and `--fail-on`.
`docs/fleet.md` (+ SSH notes) use schema 2 and exit 15.

### Phase 148 — Exit-code test

**Status:** Done

**Deliver:** Make the documented exit-code table a test against `exit_codes.c`.
`tests/test_exit_codes.c` asserts codes 0/2/10–15/20–21 and names.

---

## Release (149–153)

### Phase 149 — WinGet hash script

**Status:** Done

**Deliver:** Generate the winget YAML hashes from the release zip in one script.
`scripts/update-winget-hashes.ps1` patches `packaging/winget/*.yaml` from dist zips.

### Phase 150 — Static CRT gate

**Status:** Done

**Deliver:** Fail that script if `verify-portable-exe.ps1` finds `VCRUNTIME140.dll`.
`update-winget-hashes.ps1` expands each zip and runs the portable CRT check first.

### Phase 151 — Signing in the release notes

**Status:** Done

**Deliver:** Write `SIGNING.txt` contents into the GitHub Release body.
Release workflow prepends Authenticode status from the x64 zip’s `SIGNING.txt`.

### Phase 152 — Checksum command

**Status:** Done

**Deliver:** Add a user command that checks a downloaded zip against the `.sha256` sidecar.
`wintune checksum FILE.zip [--sidecar PATH]`.

### Phase 153 — PATH helper

**Status:** Done

**Deliver:** Make `Add-To-Path` refuse a duplicate PATH entry.
`pack/Add-To-Path.ps1` exits 1 when the folder is already on the user PATH.

---

## Follow-ups from the docs (154–157)

These were described in the docs and had no phase.

### Phase 154 — Azure Trusted Signing

**Status:** Done

**Deliver:** Sign release binaries with Azure Trusted Signing over GitHub
OIDC, before the zip. Do not store a long-lived certificate or client secret
in the repo. Keep the existing PFX path as a fallback. `signtool verify /pa`
stays the release gate. Tenant-specific names stay out of the public
workflow.
`sign.ps1` Trusted Signing path + Release `azure/login` when
`WINTUNE_TRUSTED_SIGNING=true` (endpoint/account/profile via repo vars).

### Phase 155 — Winget manifest publish

**Status:** Done

**Deliver:** After a stable release, submit `packaging/winget/` to
winget-pkgs. Phase 149 fills the hashes. This phase performs the submission.
It does not run on pull requests.
`scripts/publish-winget.ps1` + Release job gated on stable +
`WINTUNE_WINGET_PUBLISH`.

### Phase 156 — Retire schema 1

**Status:** Done

**Deliver:** Remove the `--schema-version 1` pin after the deprecation window
documented in `json-changelog.md`. Default output stays schema 2.
`--schema-version 1` is a usage error; emit path is schema 2 only.

### Phase 157 — Opt-in update check

**Status:** Done

**Deliver:** Add an opt-in check for a newer GitHub release. Off by default.
It sends no machine data, scan, or report. `scan`, `doctor`, and the service
do not call it. This is the only network exception in this file.
`wintune check-update` (WinHTTP → GitHub releases/latest only).
