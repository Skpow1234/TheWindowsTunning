# WinTune

[![License: MIT](https://img.shields.io/badge/License-MIT-yellow.svg)](LICENSE)
[![CI](https://github.com/Skpow1234/TheWindowsTunning/actions/workflows/ci.yml/badge.svg)](https://github.com/Skpow1234/TheWindowsTunning/actions/workflows/ci.yml)
[![Platform: Windows 10 | 11](https://img.shields.io/badge/Platform-Windows%2010%20%7C%2011-0078D6?logo=windows&logoColor=white)](#supported-platforms)
[![Language: C17](https://img.shields.io/badge/Language-C17-00599C?logo=c&logoColor=white)](#build)
[![Build: CMake](https://img.shields.io/badge/Build-CMake-064F8C?logo=cmake&logoColor=white)](#build)
[![Compiler: MSVC](https://img.shields.io/badge/Compiler-MSVC-5C2D91?logo=visualstudio&logoColor=white)](#build)
[![Version: 0.3.0](https://img.shields.io/badge/Version-0.3.0-blue.svg)](docs/roadmap.md)
[![Status: Done](https://img.shields.io/badge/Status-Phases%200%E2%80%9381%20Done-brightgreen.svg)](#project-status)

**Native Windows performance diagnostics. Measure bottlenecks. Explain impact. Apply safe fixes.**

WinTune is a native, terminal-first Windows performance doctor written in C. It
inspects your machine using official Windows APIs, explains what it finds in
plain language, and applies only safe, reversible changes after you approve
them.

```text
WinTune System Scan

OS: Windows 11 Pro x64
Host: DESKTOP-9KD2
Uptime: 3d 04h
Power: Balanced (AC)

CPU:
  Usage: 7.7%
  Logical processors: 32

Memory:
  Used: 21.6 GB / 63.9 GB (33.8%)

Disk:
  C:\ 272.8 GB free / 892.8 GB (30.6% free)
  Active time: 4%

Top Processes by Memory:
PID      Process                            Memory      Private
13136    Cursor.exe                         1.1 GB       1.1 GB
24628    Discord.exe                      606.7 MB     533.5 MB

Recommendations:
[WT-POWER-001] Use a higher-performance power plan while plugged in
  Severity: low | Risk: low | Confidence: 85% | reversible
  Why: On AC power with the 'Balanced' plan. While plugged in, the High
       performance plan can improve responsiveness for heavy workloads.
  Action: wintune power --set performance
```

---

## What WinTune is

- **Native and lightweight** — a single `wintune.exe`, no runtime to install.
- **CLI-first, TUI-second** — fully scriptable; an optional live dashboard.
- **SSH-friendly** — runs as a normal terminal command over OpenSSH.
- **Safe by default** — read-only unless you explicitly approve a change.
- **Local-first** — no cloud, no telemetry, no account, no background upload.
- **Explainable** — every recommendation says what was measured, why it
  matters, the action, the risk, and how to undo it.

## What WinTune is **not**

WinTune is **not** a fake "PC cleaner", registry-tweaking booster, debloater,
antivirus replacement, FPS optimizer, or RAM cleaner. It never disables
security tools, deletes system files, or promises magical speedups. See
[`docs/safety.md`](docs/safety.md).

---

## Supported platforms

- **Runtime:** Windows 10 and Windows 11, 64-bit (**x64** and **ARM64**).
- **Build:** MSVC (Visual Studio 2022 / 2026 Build Tools). clang-cl optional.
- **Shells for building/running:** PowerShell, CMD, Git Bash, and WSL (interop).
  See [`docs/shells.md`](docs/shells.md). WinTune itself is always `wintune.exe`
  (not a Linux ELF).

---

## Build

Requirements: CMake 3.24+ and the MSVC C toolchain (Visual Studio 2022 Build
Tools or newer).

### Option A — helper script (recommended)

| Terminal | Command |
| -------- | ------- |
| **PowerShell** | `.\scripts\build.ps1` |
| **CMD** | `scripts\build.cmd` |
| **Git Bash** | `./scripts/build` |
| **WSL** | `./scripts/build` (calls Windows PowerShell via interop) |

Do **not** run `./scripts/build.ps1` from Git Bash or WSL — `.ps1` is PowerShell;
Bash will fail on `param(` with a syntax error. Use `./scripts/build` instead.

**PowerShell** (from the repo root):

```powershell
.\scripts\build.ps1              # Debug (default)
.\scripts\build.ps1 -Config Release
```

**Git Bash / WSL** (from the repo root):

```bash
./scripts/build                  # recommended
./scripts/build -Config Release
./scripts/test -Config Release
./scripts/lint
./build/Release/wintune.exe help
```

**CMD:**

```cmd
scripts\build.cmd
```

The executable is produced at `build\Debug\wintune.exe` (or `Release` when
built with `-Config Release`).

Full shell matrix (build, test, package, release, running `wintune.exe`):
[`docs/shells.md`](docs/shells.md).

Testing (unit + full CLI smoke): [`docs/testing.md`](docs/testing.md).

### Option B — CMake directly

```powershell
cmake -S . -B build
cmake --build build --config Debug
```

Other scripts (same names in Bash without `.ps1`):

| Bash | PowerShell |
|------|------------|
| `./scripts/test` | `.\scripts\test.ps1` |
| `./scripts/smoke` | `.\scripts\smoke.ps1` |
| `./scripts/clean` | `.\scripts\clean.ps1` |
| `./scripts/package` | `.\scripts\package.ps1` |
| `./scripts/lint` | `.\scripts\lint.ps1` |
| `./scripts/release` | `.\scripts\release.ps1` |

---

## CI/CD

GitHub Actions runs on every push and pull request to `main`:

- **Lint** — MSVC `/W4` with warnings as errors (`/WX`)
- **Build** — Debug and Release on Windows x64
- **Unit tests** — `scripts/test.ps1`
- **CLI smoke** — `scripts/smoke.ps1 -SkipSlow` (full command surface)

**Releases:** push a semver tag to publish a portable ZIP to GitHub Releases:

```bash
git tag v0.3.0
git push origin v0.3.0
```

Local equivalents:

```powershell
.\scripts\lint.ps1
.\scripts\package.ps1 -Config Release -Arch x64 -Zip
.\scripts\release.ps1 -Version 0.3.0
```

```bash
# Git Bash / WSL
./scripts/lint
./scripts/package -Config Release -Arch x64 -Zip
./scripts/release -Version 0.3.0
```

Packaging details: [`docs/packaging.md`](docs/packaging.md).
Shell matrix: [`docs/shells.md`](docs/shells.md).

### WinGet

```powershell
winget install --id WinTune.WinTune -e
```

That puts `wintune` on your PATH. Then open a new terminal and run `wintune doctor`.

### Portable ZIP (GitHub Releases)

The release artifact `WinTune-x.y.z-win-x64.zip` is **not a GUI app**. Do not
double-click `wintune.exe` — it prints help and exits, so the window closes
immediately.

**To run WinTune from the ZIP:**

1. Extract the ZIP to a folder (e.g. `C:\Tools\WinTune`). Check **`ARCH.txt`**
   matches your PC (`x64` vs `arm64`).
2. Optional: run **`Add-To-Path.cmd`**, then open a **new** terminal so
   `wintune` is on PATH.
3. Double-click **`Launch-WinTune.cmd`** for an interactive prompt with the
   full CLI, **or** double-click **`wintune.exe`** for the built-in menu, **or**
   **`Start-Tray.cmd`** for the system tray icon, **or**
4. Open **PowerShell**, **CMD**, or **Git Bash** and run commands directly:

```powershell
.\wintune.exe doctor
.\wintune.exe scan
.\wintune.exe help
```

```bash
# Git Bash
./wintune.exe doctor
./wintune.exe scan --json
```
At the `wintune>` prompt you can type any command and options (e.g.
`scan --samples 3`, `top --watch`, `startup --include-tasks`).

Read `QUICKSTART.txt` in the ZIP for a short guide.

---

## Usage

```powershell
wintune help            # usage
wintune version         # version info
wintune scan            # full local scan (implemented)
wintune top             # top processes by memory (implemented)
wintune top --limit 20  # show more rows (capped at 32)
wintune top --page 2    # next page of the full process list
wintune top --watch     # live refresh in place (q or Ctrl+C to quit)
wintune recommend       # explainable recommendations, no changes (implemented)
wintune doctor          # scan + recommendations + summary (implemented)
wintune startup         # startup entries (registry + folders) (implemented)
wintune services        # service state, start type, PID (implemented)
wintune power           # current plan + recommendation (implemented)
wintune tui             # live terminal dashboard (implemented)
```

### Safe apply actions

Mutating commands always confirm first (or take `--yes`), require admin only
when the change does, and write rollback metadata where practical:

```powershell
wintune power                       # show current plan, source, recommendation
wintune power --set performance     # switch to an existing scheme (balanced|performance|saver|ultimate)
wintune apply WT-POWER-001          # apply a recommendation by id
wintune apply WT-STARTUP-DISABLE "HKCU\Run:App"   # disable startup entry
wintune apply WT-TASK-DELAY "task:\Vendor\App" --seconds 30
wintune startup disable "<id>"      # toggle a startup entry (StartupApproved flag; reversible)
wintune startup enable  "<id>"
wintune services restart <name>     # stop+start a service (admin; critical services refused)
wintune rollback list               # list saved rollback records
wintune rollback apply <id>         # undo a recorded change
wintune report                      # write a performance report (text or JSON)
```

### Performance report

```powershell
wintune report                           # text report to stdout
wintune report --format json             # JSON report to stdout
wintune report --json                    # same as --format json
wintune report --output report.txt       # write text report to a file
wintune report --format json --output report.json
```

The text report adds bottlenecks, risk notes, and pointers to `startup` /
`services` beyond the basic scan summary. JSON uses the same schema as
`wintune scan --json`.

Rollback records are stored under `%LOCALAPPDATA%\WinTune\rollback`. Power-plan
switches and startup toggles are fully reversible via `rollback apply`.

### Live dashboard (`tui`)

```powershell
wintune tui                    # live CPU/RAM/disk/network + processes
wintune tui --interval 2000    # refresh every 2 seconds (default 1000 ms)
wintune tui --no-color         # disable ANSI colors
wintune tui --no-unicode       # ASCII bars/borders
wintune tui --safe-terminal    # conservative: ASCII + no color (SSH/unknown)
```

Keys: `q` quit (also `Esc`/Ctrl+C), `r` refresh, `o` overview, `d` disk,
`m` memory, `n` network, `p` power, `s` services, `?` help. The dashboard is
read-only and always restores the terminal (cursor + main screen) on exit. It
requires an interactive terminal; in a non-interactive session it exits with a
hint to use `scan` or `top --watch`.

`startup` and `services` are read-only inventories:

```powershell
wintune startup --include-services   # also list auto-start services
wintune startup --json
wintune services --auto              # filters: --auto --running --stopped --failed
wintune services --failed            # auto-start services that are stopped
wintune services --json
```

Common options for `scan`/`top` today:

```powershell
wintune scan --interval 1000   # CPU sampling interval (ms)
wintune top --limit 15         # number of rows (capped at 32)
wintune top --page 2           # page through the full process list
wintune top --watch            # live monitor (default 1000 ms)
wintune top --watch --interval 2000   # refresh every 2 seconds
```

`top --watch` refreshes the table in place without entering the full TUI. It
requires an interactive terminal; in a non-interactive/piped session it prints
a single snapshot instead. The cursor is always restored on exit.

Full command reference: [`docs/cli.md`](docs/cli.md).

### JSON automation

Almost every public command supports `--json` (and often `--output` for an
atomic UTF-8 write). That includes `scan`, `top`, `doctor`, `recommend`,
`report`, `startup`, `tasks`, `services`, `power`, `updates`, `blockers`,
`storage`, `reliability`, `memory`, `maintenance`, `apps`, `boot`,
`service status`, `rollback list`, `history`, `baseline`, `snooze`,
`fleet pack`, `apply --dry-run`, and `commands --json`. See
[`docs/cli.md`](docs/cli.md) for the full matrix.

```powershell
wintune scan --json
wintune scan --json --output report.json
wintune top  --json --limit 20
wintune recommend --json
wintune commands --json
```

The scan document has a stable shape:

```json
{
  "version": "0.3.0",
  "timestamp_utc": "2026-06-11T08:00:13Z",
  "system":  { "available": true, "os": "Windows 11 Pro", "arch": "x64", "hostname": "...", "uptime_ms": 0 },
  "cpu":     { "available": true, "logical_processors": 32, "total_usage_percent": 14.1 },
  "memory":  { "available": true, "total_bytes": 0, "available_bytes": 0, "used_bytes": 0, "used_percent": 35.3 },
  "disk":    { "available": true, "volumes": [ { "root": "C:\\", "total_bytes": 0, "free_bytes": 0, "free_percent": 30.5, "active_available": true, "active_percent": 12.0 } ], "active_available": true, "active_percent": 4.0 },
  "power":   { "available": true, "plan": "Balanced", "plan_name": "Balanced", "on_ac": true, "battery_percent": null },
  "processes": { "available": true, "top": [ { "pid": 0, "name": "...", "working_set_bytes": 0, "private_bytes": 0, "read_bytes": 0, "write_bytes": 0, "cpu_percent": null } ] },
  "recommendations": [
    { "id": "WT-POWER-001", "title": "...", "severity": "low", "risk": "low", "reason": "...", "action": "wintune power --set performance", "requires_admin": false, "rollback_available": true, "confidence_percent": 85, "confidence_basis": "...", "publisher": null, "signature": null }
  ]
}
```

Each section carries an `available` flag so partial failures are visible
rather than fatal. `cpu_percent` is `null` until per-process CPU lands in a
later phase. Recommendations are deterministic and explainable; pass
`--no-recommendations` to `scan` to omit them.

### Over SSH

WinTune works through the Windows OpenSSH Server as a normal terminal program.
One-shot commands (`ssh host "wintune scan --json"`) are non-interactive: no
ANSI on stdout, no confirmation prompts (use `--yes` for mutating commands).
JSON output includes a `session` object (`interactive`, `remote`, `elevated`).

```bash
ssh user@windows-host "wintune scan"
ssh user@windows-host "wintune scan --json"
ssh user@windows-host "wintune doctor --json"
ssh user@windows-host "wintune top --watch"    # single snapshot over one-shot SSH
ssh -t user@windows-host "wintune tui --safe-terminal"
```

See [`docs/ssh.md`](docs/ssh.md).

---

## Safety principles

- Read-only commands never modify the system and avoid requiring admin.
- Mutating commands require confirmation unless `--yes` is passed.
- Dangerous actions are blocked even with `--yes`.
- Changes write rollback metadata where practical.

Full details: [`docs/safety.md`](docs/safety.md).

---

## Project status

WinTune **v0.3.0** ships the CLI, TUI, service, packaging, tray, and
end-user release polish.

| Phase | Scope | Status |
| ----- | ----- | ------ |
| 0 | Skeleton: build, `help`, `version`, logging, errors | Done |
| 1 | Basic metrics: `scan`, `top` (CPU, memory, disk, processes) | Done |
| 2 | JSON output for `scan` / `top` (`--json`, `--output`) | Done |
| 3 | `top --watch` live refresh | Done |
| 4 | Recommendation engine, `recommend`, `doctor` | Done |
| 5 | `startup`, `services` | Done |
| 6 | `tui` dashboard | Done |
| 7 | Safe apply actions: `power --set`, `apply`, startup toggle, service restart, `rollback` | Done |
| 8 | `report` (text + JSON, `--output`) | Done |
| 9 | SSH hardening (session detection, safe-terminal, JSON session metadata) | Done |
| 10 | ETW boot/login analysis (`boot analyze`, `boot trace`, `startup --measured`) | Done |
| 11 | Background agent / Windows Service (`service install`, `--via-service`) | Done |
| 12 | Scheduled tasks + startup depth (`tasks`, `--include-tasks`, delay) | Done |
| 13 | Windows Update & reboot readiness (`updates`, WT-UPDATE-*) | Done |
| 14 | Restart Manager integration (`blockers`, WT-BLOCKER-001) | Done |
| 15 | Metrics depth (per-process CPU, disk rates, multi-sample scan) | Done |
| 16 | Apply actions v2 + rollback completeness | Done |
| 17 | Fleet / automation hardening | Done |
| 18 | Packaging + ARM64 (`package.ps1`, `--log-file`, dual-arch releases) | Done |
| 19 | Optional tray / native GUI (never Electron) | Done |
| 20 | TUI polish & UX | Done |
| 21 | Distributable executable (end-user release) | Done |
| 22 | Publisher & signature metadata | Done |
| 23 | Binary provenance | Done |
| 24 | Smart impact scoring v2 | Done |
| 25 | Disk counters in scan model | Done |
| 26 | Per-volume disk activity | Done |
| 27 | Per-process network (TCP EStats) | Done |
| 28 | GPU / display readiness (read-only) | Done |
| 29 | Thermal & power budget (read-only) | Done |
| 31 | Reboot-spanning boot ETW (`boot arm` / `status` / `disarm`) | Done |
| 32 | Cold vs warm boot profiles (history + gated WT-BOOT-001) | Done |
| 33 | Driver / service start waterfall (`boot analyze`) | Done |
| 34 | Startup delay orchestration (`startup delay-plan`) | Done |
| 35 | Recommendation confidence engine | Done |
| 36 | Apply preview / dry-run | Done |
| 37 | Service restart rollback metadata | Done |
| 38 | Guided doctor plan | Done |
| 39 | Uninstall advisor (read-only) | Done |
| 40 | TUI historical sparklines | Done |
| 41 | TUI before/after compare | Done |
| 42 | Tray mini-doctor | Done |
| 43 | Accessibility & SSH TUI | Done |
| 44 | Service policy profiles | Done |
| 45 | Named-pipe ACL hardening | Done |
| 46 | Fleet report pack | Done |
| 47 | JSON schema v2 + compatibility | Done |
| 48 | Storage health (read-only) | Done |
| 49 | Memory dump / WER signals | Done |
| 50 | Pagefile & commit charge depth | Done |
| 51–53 | Maintenance windows, Authenticode CI, installer/channels | Done |
| 54 | Full process list (`top --page`) | Done |
| 55 | Process identity (parent, session, integrity) | Done |
| 56 | Hung processes (wait chain, read-only) | Done |
| 57 | Per-process GPU engine time | Done |
| 58 | UDP byte rates beside TCP EStats | Done |
| 59 | Disk latency percentiles | Done |
| 60 | Storage temperature and NVMe health log | Done |
| 61 | Windows 11 power mode and battery rate | Done |
| 62 | Memory compression, standby, and modified pages | Done |
| 63 | Handle and GDI counts on the process table | Done |
| 64 | Loudest DPC or interrupt when user CPU is quiet | Done |
| 65 | Monitor inventory, refresh rate, and HDR | Done |
| 66 | Exclusive-mode audio endpoints as a latency hint | Done |
| 67 | Search indexer backlog | Done |
| 68 | Defender real-time status | Done |
| 69 | Per-adapter network throughput, including VPN and virtual switches | Done |
| 70 | Short-lived processes across the sample window | Done |
| 71 | Collector timing | Done |
| 72 | PDH query reuse inside one scan | Done |
| 73 | Counter catalog | Done |
| 74 | Numbers in recommendation reasons | Done |
| 75 | Confidence basis in text and doctor plan | Done |
| 76 | Doctor groups (measured / advisory / applyable) | Done |
| 77 | Doctor next command | Done |
| 78 | Suppress duplicate startup findings (Run/folder/task) | Done |
| 79 | Publisher and signature on startup/task findings | Done |
| 80 | Explain low confidence (sample / boot / access) | Done |
| 81 | Per-command help (flags / exits / mutate) | Done |
| 82–114 | Explain, apply, history, TUI polish | Done |
| 115–124 | TUI read-only contract, CLI/JSON automation | Done |
| 125–132 | Local service ops (cache age, repair, log) | Done |
| 133–140 | Boot analysis depth (medians, unsigned drivers, tray arm, confidence, trace cleanup) | Done |
| 141–148 | Fleet packs (schema 2 check, CSV, redact, diff; no upload) | Done |
| 149–153 | Release (winget hashes, CRT gate, SIGNING notes, checksum, PATH) | Done |
| 154–157 | Trusted Signing, winget publish, schema 1 retirement, opt-in update check | Planned |

Unknown commands print a clear notice and exit non-zero (usage).

### Current limitations

- `--json` and atomic `--output` (temp then replace) work across the public CLI
  (see JSON automation above). `wintune commands --json` lists name / mutates /
  admin for scripting.
- `wintune fleet pack --input <dir>` bundles multi-host JSON reports locally (no upload).
- `top --watch` is live when stdin and stdout are both interactive; it falls
  back to a single snapshot over piped/one-shot SSH (silent fallback with
  `--json`). `top --watch --ndjson` streams one JSON document per refresh.
- Local defaults (`samples`, `interval_ms`, `theme`) may be set in
  `%LOCALAPPDATA%\WinTune\settings.json`.
- Remote SSH sessions auto-enable conservative rendering (`--safe-terminal`
  semantics) for interactive PTY sessions.
- `scan` and unpaged `top` keep a top-K cap of 32. `wintune top --page` walks
  the rest of the process list (page size 32). The TUI still shows a top-K view.
- Per-process CPU and disk I/O rates are sampled during `scan` and `top`; very
  short-lived processes may be missed.
- Recommendations cover power, memory, disk free space, disk activity
  (system-wide and per-volume), CPU, reliability, and maintenance-window
  overlap (Defender/WU/optimize — never disable those).
- Disk activity uses one PDH window per scan sample for PhysicalDisk(_Total)
  and LogicalDisk per fixed volume; multi-sample scans average those values.
- `power --set` switches only to power schemes that already exist on the
  machine (it never creates custom plans); the previous scheme is captured for
  rollback, including custom plans.
- `apply` uses a central action map for power, startup disable/delay, and task
  disable/delay. Memory/disk/CPU/boot/update recommendations remain advisory.
  Use `--dry-run` to preview the change and rollback payload without mutating.
  See [`docs/apply.md`](docs/apply.md).
- `startup enable/disable` toggles the Windows StartupApproved flag (the same
  one Task Manager uses) and never deletes the underlying Run value or startup
  file. HKLM-scoped entries (`HKLM\Run`, common Startup folder) require admin.
  Startup "impact" uses heuristics by default; `wintune startup --measured`
  correlates entries with Windows boot/login metrics when available (may require
  elevation). Boot analysis reads the Diagnostic-Performance event log — on some
  systems that returns access denied without an elevated shell; `scan`/`doctor`/`report`
  continue without boot data, while `boot analyze` asks for admin. See
  [`docs/boot.md`](docs/boot.md#admin-requirements). Scheduled task inspection is
  available via `wintune tasks list` and `wintune startup --include-tasks`.
  See [`docs/tasks.md`](docs/tasks.md).
- `services restart` requires elevation and refuses a denylist of
  critical/security services. On success it writes a `service_restart` audit
  rollback record (pre/post state+PID); restart is not reversible to the prior
  process instance.
- The `tui` dashboard is read-only and keyboard-driven (no mouse). Network
  throughput is computed from interface byte-counter deltas between refreshes.
  Applying changes from the dashboard is intentionally not supported.

---

## Documentation

- [`docs/roadmap.md`](docs/roadmap.md) — phased delivery plan and feature catalog
- [`docs/architecture.md`](docs/architecture.md) — how the codebase is layered
- [`docs/safety.md`](docs/safety.md) — what WinTune will and will not do
- [`docs/cli.md`](docs/cli.md) — command reference
- [`docs/tui.md`](docs/tui.md) — terminal dashboard
- [`docs/ssh.md`](docs/ssh.md) — remote usage
- [`docs/boot.md`](docs/boot.md) — boot/login analysis (Phases 10 & 31)
- [`docs/tasks.md`](docs/tasks.md) — scheduled tasks and startup delay (Phase 12)
- [`docs/updates.md`](docs/updates.md) — Windows Update and reboot readiness (Phase 13)
- [`docs/blockers.md`](docs/blockers.md) — Restart Manager and reboot blockers (Phase 14)
- [`docs/metrics.md`](docs/metrics.md) — what is measured and how
- [`docs/ci.md`](docs/ci.md) — GitHub Actions, lint, and releases
- [`docs/packaging.md`](docs/packaging.md) — portable ZIP, PATH helper, optional installer
- [`docs/channels.md`](docs/channels.md) — stable/beta channels and release artifacts
- [`docs/release-checklist.md`](docs/release-checklist.md) — pre-tag release checklist
- [`docs/signing.md`](docs/signing.md) — optional Authenticode guidance
- [`docs/winget.md`](docs/winget.md) — WinGet package (`WinTune.WinTune`)
- [`docs/milestones.md`](docs/milestones.md) — phases 54–157

---

## License

Released under the MIT License. See [`LICENSE`](LICENSE).
