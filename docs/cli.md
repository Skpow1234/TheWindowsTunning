# WinTune CLI Reference

WinTune is CLI-first. Every feature is usable from the command line without the
TUI. Output is scriptable and supports a stable JSON mode for automation.

```text
Native Windows performance diagnostics.
Measure bottlenecks. Explain impact. Apply safe fixes.
```

Executable: `wintune.exe` — primary command: `wintune`.

Works from **PowerShell**, **CMD**, **Git Bash**, and **WSL** (Windows interop
invoking `wintune.exe`). Build/script wrappers: see [`shells.md`](shells.md).

---

## Commands at a Glance

```bash
wintune scan        # full local scan
wintune top         # process usage snapshot (or --watch)
wintune tui         # live terminal dashboard
wintune startup     # startup entries and estimated impact
wintune tasks        # scheduled tasks (logon/boot startup impact)
wintune updates      # Windows Update and reboot readiness
wintune blockers     # apps/files blocking restart or updates
wintune storage      # storage reliability / failure-prediction (read-only)
wintune reliability  # recent crashes / unexpected shutdowns (WER signals)
wintune memory       # physical RAM, commit charge, memory lists, hard-fault rate
wintune maintenance  # Defender/WU/optimize overlap with high load
wintune apps         # uninstall advisor (read-only; never uninstalls)
wintune boot        # boot/login performance analysis (Phase 10)
wintune service     # WinTune Windows Service install/manage (Phase 11)
wintune services    # Windows SCM service listing
wintune power       # current power plan + recommendations
wintune recommend   # recommendations without applying
wintune apply       # apply a specific recommendation
wintune snooze      # hide a recommendation id locally (no system change)
wintune report      # write a local performance report
wintune doctor      # scan + recommend + summary (best for normal users)
wintune tray        # system tray icon (native Win32, read-only by default)
wintune rollback    # list / apply rollback records
wintune fleet       # pack multi-host JSON reports into a local ZIP
wintune version     # version info
wintune help        # usage (read-only vs mutating sections)
wintune help scan   # flags, exit codes, whether it mutates
wintune apply --help
```

---

## Global Options

```bash
--help             # general help, or per-command help after a command name
--version
--verbose          # show INFO/verbose logs
--debug            # show DEBUG logs
--json             # machine-readable output only
--json-errors      # emit JSON error document on failure
--compact-json     # minified JSON (no pretty-printing)
--ndjson           # one JSON document per line (implies compact)
--no-color         # disable ANSI colors
--no-unicode       # ASCII fallback rendering
--safe-terminal    # conservative rendering for SSH/unknown terminals
--output <path>    # write output to a file
--input <path>     # input directory (fleet pack)
--yes              # confirm mutating actions (dangerous actions still blocked)
--dry-run          # preview apply/startup/power changes without mutating (--preview alias)
--plan             # doctor: sequenced guided plan (optional focus mode)
--next             # doctor: with --plan, apply first reversible step only
--fail-on high|critical  # doctor: exit 15 when severity threshold matches
--via-service      # route privileged work through WinTune service
--log-file <path>  # append verbose/debug logs to a file (also stderr)
--schema-version 2    # JSON schema major (2 only; schema 1 removed — Phase 156)
```

#### `--log-file` line format (Phase 123)

Stable grammar (UTF-8, one line per event, append mode; also mirrored to stderr):

```text
[<LEVEL>] <message>
```

| Token | Values |
|-------|--------|
| `LEVEL` | `ERROR`, `WARN`, `INFO`, `DEBUG`, `TRACE` |
| `message` | Single-line UTF-8 text (no embedded newlines) |

Default level is `WARN`. `--verbose` raises to `INFO`; `--debug` to `DEBUG`.
There is no timestamp prefix today — keep parsers keyed on `[LEVEL]`.

#### Local defaults (`settings.json`, Phase 119)

Optional keys under `%LOCALAPPDATA%\WinTune\settings.json`:

```json
{
  "theme": "compact",
  "samples": 1,
  "interval_ms": 200
}
```

Applied only when the matching CLI flag is omitted. TUI `v` still saves `theme`
and preserves the other keys.

#### Shell completions (Phase 120)

Portable package includes:

- `completions/wintune.ps1` — PowerShell `Register-ArgumentCompleter`
- `completions/wintune.bash` — bash `complete -F`

JSON schema, exit codes, and fleet patterns: [`json-schema.md`](json-schema.md),
[`fleet.md`](fleet.md).

### Global Rules

- Read-only commands must not require admin where possible.
- Mutating commands require confirmation unless `--yes` is explicitly passed.
- Dangerous actions are blocked even with `--yes`.
- JSON mode must not include decorative text.
- TUI mode must not be required for automation.
- CLI must remain fully useful without the TUI.

---

## `wintune scan`

Runs a full local scan: OS version, architecture, uptime, CPU (including
DPC and interrupt time), memory, disk
(usage + active time + per-volume LogicalDisk activity), GPU/display readiness,
network status, top CPU/memory/disk processes, current
power plan, startup entries, auto-start services, and basic recommendations.
JSON `dpc_percent` and `interrupt_percent` are null when those counters are
missing. `kernel_source` is a driver file name only when CPU is high, DPC
or interrupt time is a real share of that CPU, and user processes are quiet.
Otherwise it is null. Naming the driver requires an administrator. WinTune
does not install a driver. Active audio endpoints are listed with `exclusive`
and `exclusive_only`. Those are null when the shared-mode probe does not
answer. An exclusive endpoint is a latency hint (`WT-AUDIO-001`). WinTune
does not change the device or its exclusive-mode setting. The Windows Search
catalog reports `status`, `items_indexed`, and `backlog_items`. Those are
null when the catalog could not be read. A large backlog or a full crawl
is advisory `WT-SEARCH-001`. WinTune does not disable Search. Defender
real-time protection is reported as `realtime_protection`. It is null when
the Defender status class could not be read. WinTune does not change
Defender and does not offer a disable action. Operational network adapters
are listed with `kind` and receive/send bytes per second, including VPN and
virtual switches. A missing rate is null. WinTune does not change network
settings. `short_lived` lists processes that exited during the sample
window (PID, parent PID, name). The array is empty when none exited.
WinTune does not end processes. `timing` reports how long each collector
took, in milliseconds. `total_ms` is the sum. The pause between samples is
not included. A multi-sample scan reuses its PDH queries instead of opening
them again for every sample. The sample interval is unchanged.

```bash
wintune scan
wintune scan --json
wintune scan --output report.json
wintune scan --no-recommendations
wintune scan --samples 5
wintune scan --interval 1000
```

Text output example:

```text
WinTune System Scan

OS: Windows 11 x64
Uptime: 3d 04h
Power: Balanced

CPU:
  Usage: 24.3%
  Logical processors: 16

Memory:
  Used: 21.4 GB / 32.0 GB
  Pressure: Medium

Disk:
  C: 141.2 GB free / 512.0 GB
  Active time: 82%
  Throughput: 12.4 MB/s read, 3.1 MB/s write

Top Processes:
PID     Process              CPU%     Memory      Disk I/O
8420    chrome.exe           18.2     2.4 GB      12 MB/s
9921    docker.exe           11.4     1.7 GB      4 MB/s
5312    MsMpEng.exe          8.1      640 MB      51 MB/s

Recommendations:
[WT-POWER-001] Current power plan is Balanced. Use Performance while plugged in.
[WT-DISK-001] Disk active time is high. Review top disk I/O processes.
```

---

## `wintune top`

Displays process usage. Prints a one-time snapshot by default.

```bash
wintune top
wintune top --sort cpu
wintune top --sort memory
wintune top --sort disk
wintune top --sort network
wintune top --include-network
wintune top --limit 20
wintune top --page 2 --page-size 32
wintune top --watch
wintune top --watch --ndjson --duration 2000 --interval 500
wintune top --interval 1000
wintune top --json
```

`--ndjson` implies `--json`. With `--watch`, each refresh emits one JSON
document per line (NDJSON). Non-interactive sessions default to a single
refresh unless `--duration` is set.

Without `--page`, `top` is a top-K snapshot. `--limit` defaults to 12 and is
capped at 32. `scan` stores at most 32 processes the same way.

`--page` (1-based) walks the full enumerated list, one page at a time.
`--page-size` defaults to 32 and is capped at 32. In page mode `--limit` is
ignored. A page past the end exits 12 (`not_found`). Page 1 of an empty list
is a successful empty table. Text output starts with a range header such as
`Processes 33-64 of 180 (page 2 of 6)`. If the machine has more processes than
the 8192 enumeration cap, that header says the list was truncated.

Each row includes `handle_count` and `gdi_count`. Text shows `-` when that
count could not be read. JSON uses null for the same case. A zero is a real
count. WinTune does not close handles or GDI objects.

JSON from `--page` adds `page`, `page_size`, `page_count`, `total`, and
`truncated` next to the `processes` array. A plain `top --json` snapshot does
not add those keys.

`--include-network` (also implied by `--sort network`) samples **TCP Extended
Stats** via IP Helper and **UDP byte rates** from Microsoft-Windows-TCPIP
summary events during the same window. It is off by default because enabling
EStats and a short real-time trace adds overhead. It does **not** capture
payloads or store addresses. Text tables add Net R / Net W and UDP R / UDP W.
JSON adds `net_recv_bytes_per_sec` / `net_send_bytes_per_sec` and
`udp_recv_bytes_per_sec` / `udp_send_bytes_per_sec` (null when that side was
not sampled). UDP rates need an administrator; without one the UDP fields
stay null and TCP rates still appear. A measured process with no UDP
datagrams in the window is 0.

JSON process rows include provenance (`publisher`, `product_name`, `location`,
`unusual_location`, …) plus `parent_pid`, `session_id` (null when unread), and
`integrity` (`unknown`, `untrusted`, `low`, `medium`, `medium_plus`, `high`,
`system`, `protected`), plus `hung` and `wait_cycle`. Those two are JSON null
when the wait-chain query did not succeed. A `hung` process is blocked in
`SendMessage` or is in a deadlock (`wait_cycle`). Ordinary blocked threads are
not hangs. Text output lists hung rows only when one is found, and WinTune
does not end them. Text tables add PPID, Sess, and Integrity. `parent_pid`
is the ToolHelp parent and can be reused after that process exits. Integrity
is `unknown` when the process token cannot be opened. `!` on Loc means calm
review only.

`--watch` refreshes the table every interval **without** entering the full TUI.

```text
PID     Process             CPU%     Memory       Disk       Impact
1234    chrome.exe          24.1     2.4 GB       8 MB/s     HIGH
4420    MsMpEng.exe         11.2     640 MB       70 MB/s    DISK
9841    docker.exe          8.9      1.8 GB       2 MB/s     MEDIUM
```

---

## `wintune tui`

Starts the live terminal dashboard. See [`tui.md`](tui.md) for layout and controls.

```bash
wintune tui
wintune tui --interval 1000
wintune tui --no-color
wintune tui --no-unicode
wintune tui --safe-terminal
wintune tui --theme compact
wintune tui --theme mono
wintune tui --theme high-contrast
wintune tui --theme ssh
wintune tui --sort cpu
wintune tui --frames 2 --interval 200   # automated smoke (quit after N frames)
```

Keys (Phase 20): Space pause, `t`/`1`/`2`/`3` sort, `j`/`k` scroll, `e` export
snapshot, `?` help.
---

## `wintune startup`

Shows startup entries and estimated impact.

```bash
wintune startup
wintune startup --json
wintune startup --include-services
wintune startup --include-tasks
wintune startup --measured
wintune startup --interactive
```

Actions (confirmation required unless `--yes`). Confirm prompts (Phase 88)
show publisher, path, and measured login impact when available:

```bash
wintune startup disable "<id>"
wintune startup disable "<id>" --dry-run
wintune startup enable "<id>"
wintune startup delay "<id>" --seconds 30
wintune startup delay-plan [--seconds 30] [--include-tasks]
wintune startup delay-plan apply [--yes] [--seconds 30] [--include-tasks]
```

`delay-plan` previews staggered delays for high-impact third-party startups
(and optional logon tasks). Microsoft security / health items are listed as
SKIP and never auto-delayed. Apply uses **one batch confirmation** (or
`--yes`), then delays each recommended entry one at a time with its own
rollback record — no per-item re-prompt.

Microsoft and security startup items are not disabled by default.

Text and JSON include best-effort **publisher**, **product_name**,
**signature** status, **origin**, **location**, **unusual_location**, plus
evidence-based **impact_score** / **impact_confidence** (Phase 24). Unsigned
alone is never treated as malware; unusual location means calm review only.

---

## `wintune tasks`

Lists scheduled tasks with startup impact (Phase 12).

```bash
wintune tasks list
wintune tasks list --logon
wintune tasks list --measured
wintune tasks list --json

wintune tasks disable "<id>"
wintune tasks enable "<id>"
wintune tasks delay "<id>" --seconds 30
```

See [`tasks.md`](tasks.md).

---

## `wintune updates`

Reports Windows Update and reboot readiness (Phase 13). Read-only; never installs
updates.

```bash
wintune updates
wintune updates --json
```

See [`updates.md`](updates.md). When reboot is pending, also run `wintune blockers`.

---

## `wintune blockers`

Shows applications and files that may block restart or updates (Restart Manager).

```bash
wintune blockers
wintune blockers --json
```

WinTune never closes applications automatically.

---

## `wintune storage`

Read-only storage reliability summary. Identifies physical disks, bus/media
hints, predicted failure, Celsius from the storage temperature property, and
the NVMe health log (spare, percentage used, critical warning) when the drive
provides it. SATA drives that do not implement that log leave those fields
null. WinTune does not send ATA passthrough.

```bash
wintune storage
wintune storage --json
```

- Never wipes, formats, or “repairs” disks.
- When failure is predicted: back up data and use the vendor’s diagnostic tool.
- Advisory recommendations: `WT-DISK-005` when failure is predicted, and
  `WT-DISK-006` when temperature or NVMe health crosses a reported threshold
  (also surfaced by `recommend` / `doctor`). A missing sensor does not fire
  `WT-DISK-006`.

See [`metrics.md`](metrics.md) (Storage health).

---

## `wintune reliability`

Summarizes recent reliability signals that can explain post-crash slowness
(Phase 49): unexpected shutdowns, bugchecks, app crashes/hangs, and **local
dump/WER folder metadata only**.

```bash
wintune reliability
wintune reliability --json
```

- Never opens dump contents, never uploads dumps, never claims to repair
  corruption.
- Advisories: `WT-RELIABILITY-001` … `003` (also via `recommend` / `doctor`).

---

## `wintune memory`

Physical RAM, **commit charge** (limit / peak), standby / modified /
compression list sizes (Phase 62), and hard-fault rate (Phase 50). Explains
memory pressure without a RAM cleaner. Compression is the Memory Compression
process working set. Standby is the sum of the three standby-cache counters.

```bash
wintune memory
wintune memory --json
wintune memory --interval 500   # PDH sample for Pages Input/sec
```

- Never empties working sets or “cleans RAM”.
- Advisories: `WT-MEMORY-001` (low available), `WT-MEMORY-002` (high commit),
  `WT-MEMORY-003` (high hard-fault rate under pressure).

See [`metrics.md`](metrics.md).

---

## `wintune maintenance`

Correlate high CPU/disk samples with known Microsoft maintenance workloads
(Phase 51): Defender, Windows Update, and optimization/indexing tasks.

```bash
wintune maintenance
wintune maintenance --json
wintune maintenance --samples 5 --interval 1000
```

- Matches process names (e.g. `MsMpEng.exe`, `TiWorker.exe`, `SearchIndexer.exe`)
  and probes known Task Scheduler paths for LastRun / Running state.
- **Overlap** means a maintenance class was active while CPU or disk was hot
  during the sample window.
- Advisories: `WT-MAINT-001` … `004` (schedule off hours — never disable
  Defender or Windows Update).

---

## `wintune apps`

Uninstall advisor (Phase 39). Read-only scan of Add/Remove Programs (Uninstall)
registry metadata. Flags calm review candidates when they match high-impact
startup entries or are large third-party installs.

```bash
wintune apps
wintune apps --large
wintune apps --json
```

Default candidates are apps that match **high-impact startup** entries.
`--large` also includes large third-party installs (≥ ~2 GiB EstimatedSize).

---

## `wintune boot`

Analyzes boot and login performance from Windows Diagnostic-Performance events
(ETW-backed, summarized output).

```bash
wintune boot analyze
wintune boot analyze trace.etl
wintune boot trace --duration 60000
wintune boot arm                 # Autologger for next reboot (admin; Phase 31)
wintune boot status
wintune boot disarm
wintune boot analyze --json
```

- **`analyze`** — last boot duration, degradation, slow components.
- **`trace`** — live ETW login trace saved to `%LOCALAPPDATA%\WinTune\traces\`.

Admin may be required on some systems. See [`boot.md`](boot.md).

---

## `wintune service`

Install and manage the optional WinTune background agent (Phase 11).

```bash
wintune service status
wintune service install
wintune service start
wintune service stop
wintune service uninstall
```

Use **`--via-service`** on `scan --json`, `doctor --json`, or `apply` to delegate
privileged work to the local agent. See [`service.md`](service.md).

Global option:

```bash
wintune scan --json --via-service
```

---

## `wintune services`

Shows service status and startup type.

```bash
wintune services
wintune services --auto
wintune services --running
wintune services --stopped
wintune services --failed
wintune services --suspicious-impact
wintune services --live
wintune services --json
```

Text and JSON include best-effort **publisher**, **signature**, **origin**, and
configured **image path**. Classification is calm metadata — not a security
verdict.

Action (confirmation required unless `--yes`):

```bash
wintune services restart <name>
```

Requires administrator privileges. Critical/security services (Defender,
firewall, Windows Update, SCM core, etc.) are refused. Restart is also refused
when the service is running and has **active dependents** that Windows would
stop as part of the stop (Phase 89) — the error lists a short sample of
dependent names. On success, WinTune writes a `service_restart` **audit**
rollback record with pre/post state and PID (`wintune rollback list`). A
restart cannot restore the prior process — `rollback apply` on that id
explains this and takes no action.

Services are never disabled automatically in v1.

---

## `wintune power`

Shows current power plan and recommendations. Only switches to **existing**
Windows power schemes; a missing scheme produces a clear error.

```bash
wintune power
wintune power --set balanced
wintune power --set performance
wintune power --set saver
wintune power --set-mode best_performance
wintune power --set-mode balanced --dry-run
wintune power --json
```

Shows plan, AC/battery source, battery rate in watts when the battery
reports one (discharge or charge), estimated remaining time while draining,
whether the active plan caps processor max state, and the Windows 11 power
mode for AC and battery. JSON includes `rate_mw`, `processor_max_pct_ac` /
`_dc`, `processor_capped`, `power_mode`, `power_mode_ac`, and
`power_mode_dc`. `--set` changes an existing power **plan**. `--set-mode`
(Phase 91) changes the Windows 11 power-mode **slider** for the current
source (AC or battery) and writes a reversible `power_mode_change` record.
They are separate; do not pass both flags together.

```text
Current power plan: Balanced
Power source: AC

Recommendation:
Use High Performance while plugged in if you are compiling, gaming, or running heavy workloads.

Safe actions:
[WT-POWER-001] Switch to High Performance
```

---

## `wintune recommend`

Generates recommendations without applying anything. Categories: performance,
startup, memory, disk, power, services, updates, reliability, maintenance,
safety.

```bash
wintune recommend
```

Each recommendation includes: id, title, severity, confidence percent,
confidence basis (why that percent), reason (with the measured number that
triggered it), expected impact, risk level, requires-admin,
rollback-available, and the command to apply (if any). Text mode prints
`Confidence basis:` under each finding; JSON emits `confidence_basis`.
When confidence is low (≤70%), the basis adds `(low: one sample)`,
`(low: missing boot log)`, or `(low: access denied)` as applicable.
The same startup binary registered in Run, a Startup folder, and a logon
task yields one `WT-STARTUP-002` (and no duplicate `WT-TASK-001` for that
image). Startup and task findings attach `publisher` and `signature` (text and
JSON) from file identity when available. Recommendations are deterministic and
explainable. Active snoozed ids (Phase 92) are omitted; see `wintune snooze`.

---

## `wintune snooze`

Hides one recommendation id from `recommend` / `doctor` for a number of days.
Writes only `%LOCALAPPDATA%\WinTune\snooze.json`. No system mutation.

```bash
wintune snooze WT-POWER-001
wintune snooze WT-POWER-001 --days 14
wintune snooze list
wintune snooze list --json
wintune snooze clear WT-POWER-001
wintune snooze clear
```

- Default duration is **7** days (max **365**).
- `clear` without an id removes every snooze entry.
- Expired entries are ignored by the filter; `list` shows only still-active ones.

---

## `wintune apply`

Applies a specific recommendation by ID through the central action map
(`docs/apply.md`).

```bash
wintune apply WT-POWER-001
wintune apply WT-POWER-001 --dry-run
wintune apply WT-POWER-001 --dry-run --json
wintune apply WT-POWER-001 --yes
wintune apply WT-STARTUP-DISABLE "HKCU\Run:App"
wintune apply WT-STARTUP-DELAY "HKCU\Run:App" --seconds 30
wintune apply WT-TASK-DELAY "task:\Vendor\App" --seconds 30
wintune apply WT-POWER-001 --via-service --yes
```

- `--dry-run` / `--preview` shows the exact change and rollback payload without
  mutating (see [`docs/apply.md`](apply.md)). With `--json`, the payload includes
  a nested `rollback` object (Phase 93) matching the on-disk record body.
- Power recommendations need only the id; startup/task applies require a
  **target id** as the second argument (see `wintune startup`).
- Never applies all recommendations blindly.
- Requires confirmation and admin where necessary (`--yes` for automation/SSH).
- Logs the change and creates rollback data where practical.
- Advisory ids (memory, disk, boot analyze, etc.) report that no automatic
  action exists.
- Dangerous actions remain blocked even with `--yes`.

---

## `wintune rollback`

Lists or applies saved rollback records for power, startup, task, and service
restart audit notes.

```bash
wintune rollback list
wintune rollback list --json
wintune rollback apply <id>
wintune rollback apply <id> --yes
wintune rollback last
wintune rollback last --yes
```

`rollback last` (Phase 90) applies the newest record (time-based id). Same
confirmation rules as `apply <id>`.

JSON list entries include `action_id`, `previous_value`, and `new_value`.
See [`docs/apply.md`](apply.md) for record locations and supported types.

---

## `wintune fleet`

Bundles multi-host JSON scan reports into a **local** ZIP for offline review.
Never uploads.

```bash
wintune fleet pack --input reports/ --output fleet-pack.zip
wintune fleet pack --input reports/ --output fleet-pack.zip --json
```

- Collects top-level `*.json` files from `--input` (skips `manifest.json`).
- ZIP contains `manifest.json`, `CHECKSUMS.sha256`, and `reports/<file>.json`.
- Prints the ZIP SHA-256 after packing (also in `--json` as `zip_sha256`).
- Default `--output` is `fleet-pack.zip` when omitted.

See [`fleet.md`](fleet.md).

---

## `wintune report`

Writes a local performance report (system summary, performance summary, top
bottlenecks, startup impact, power plan status, service observations,
recommendations, risk notes).

```bash
wintune report
wintune report --format text
wintune report --format json
wintune report --output wintune-report.txt
```

---

## `wintune tray`

Native Win32 system tray (Phase 19). Read-only by default — opens consoles for
`doctor`, `report`, and `tui`. Mutating actions stay in the CLI with confirmation.

```bash
wintune tray
```

See [`docs/tray.md`](tray.md).

---

## `wintune doctor`

Friendly all-in-one: `scan + recommend + summary + guided plan`.
Default doctor output is read-only. Opt into one safe apply with `--plan --next`.

```bash
wintune doctor
wintune doctor --plan
wintune doctor --plan --json
wintune doctor --fail-on high
wintune doctor --plan --next
wintune doctor --plan --next --dry-run
wintune doctor --plan --next --yes
```

`--plan` focuses output on the sequenced checklist (still runs a scan to build
recommendations). Default `doctor` text mode appends the same guided plan after
the scan summary. Plan steps are grouped into **measured**, **advisory**, and
**applyable**, and include the same confidence percent and basis as the
underlying recommendation. The plan ends with a single **Next command** (first
applyable step, else first review step, else `none`).

`--fail-on high|critical` (Phase 117) still prints the normal doctor output,
then exits **15** (`threshold`) when any recommendation meets that severity
floor (`high` includes critical). It does not apply to `--plan --next`.

`--plan --next` (Phase 87) applies **only** that first reversible applyable
step (must have rollback) through the normal allow-listed apply path — one
confirmation (or `--yes` / `--dry-run`). There is still no apply-all /
fix-everything path. If the suggested next command is review-only, `--next`
refuses and prints the review command instead.

---

## `wintune commands`

```bash
wintune commands --json
```

Phase 124 inventory: JSON array of `{ name, mutates, admin }` for every help
topic (`mutates` / `admin` are `no`, `yes`, or `subcommands`). Without `--json`,
prints the same overview as `wintune help`.

---

See [`docs/apply.md`](apply.md) for record locations and supported types.

---

## `wintune report`

```text
WinTune 0.1.0
Build: Debug/Release
Compiler: MSVC
Arch: x64
```

---

## Exit Behavior Notes

- In JSON mode: no banners, no progress text, no ANSI colors; partial failure
  data is included inside the JSON where possible.
- Failures print a stable next step on stderr (and `win32=` / `pdh=` when known).
  With `--json-errors`, the JSON `error` object also includes `next` and optional
  `win32` / `pdh` fields.
- Non-interactive sessions are detected and rendered conservatively.
