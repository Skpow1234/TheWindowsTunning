# WinTune

[![License: MIT](https://img.shields.io/badge/License-MIT-yellow.svg)](LICENSE)
[![CI](https://github.com/Skpow1234/TheWindowsTunning/actions/workflows/ci.yml/badge.svg)](https://github.com/Skpow1234/TheWindowsTunning/actions/workflows/ci.yml)
[![Platform: Windows 10 | 11](https://img.shields.io/badge/Platform-Windows%2010%20%7C%2011-0078D6?logo=windows&logoColor=white)](#supported-platforms)
[![winget](https://img.shields.io/badge/winget-WinTune.WinTune-0078D6?logo=windows&logoColor=white)](#install)
[![Version: 0.4.0](https://img.shields.io/badge/Version-0.4.0-blue.svg)](https://github.com/Skpow1234/TheWindowsTunning/releases/tag/v0.4.0)

**Native Windows performance diagnostics.** Measure bottlenecks. Explain impact. Apply safe, reversible fixes — only after you approve them.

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

## Install

**WinGet** (recommended):

```powershell
winget install --id WinTune.WinTune -e
```

Open a new terminal, then:

```powershell
wintune doctor
```

**Portable ZIP** from [GitHub Releases](https://github.com/Skpow1234/TheWindowsTunning/releases/tag/v0.4.0):

1. Download `WinTune-0.4.0-win-x64.zip` (or `arm64`) and extract it.
2. Check `ARCH.txt` matches your PC.
3. Optional: run `Add-To-Path.cmd`, then open a **new** terminal.
4. Run `Launch-WinTune.cmd`, or from the folder:

```powershell
.\wintune.exe doctor
.\wintune.exe scan
.\wintune.exe help
```

WinTune is a terminal tool. Double-clicking `wintune.exe` alone opens a short menu (or help) and can look like it “flashed and closed” if the console exits — prefer `Launch-WinTune.cmd` or a real shell.

Verify a release zip:

```powershell
wintune checksum .\WinTune-0.4.0-win-x64.zip
```

---

## Why WinTune

| It is | It is not |
| ----- | --------- |
| A single native `wintune.exe` (C17 / MSVC, no runtime) | An Electron app or “PC cleaner” |
| CLI-first, with an optional live TUI and tray | A registry booster or FPS optimizer |
| Explainable recommendations (what / why / risk / undo) | Scareware or “one-click magic speed” |
| Local-only — no cloud, no telemetry, no account | An antivirus or security suite |
| Safe by default — mutating actions confirm first | Something that disables Defender, WU, firewall, UAC, or BitLocker |

Full rules: [`docs/safety.md`](docs/safety.md).

---

## Quick start

```powershell
wintune doctor              # scan + recommendations + next step
wintune scan                # full local snapshot
wintune recommend           # explain findings, change nothing
wintune top --watch         # live process table (q to quit)
wintune tui                 # full terminal dashboard
wintune startup             # startup inventory
wintune power               # power plan + recommendation
```

Safe apply (always confirms unless `--yes`):

```powershell
wintune power --set performance
wintune apply WT-POWER-001
wintune startup disable "<id>"
wintune rollback list
wintune rollback apply <id>
```

JSON for scripts / SSH:

```powershell
wintune scan --json
wintune doctor --json --output report.json
```

```bash
ssh user@windows-host "wintune doctor --json"
ssh -t user@windows-host "wintune tui --safe-terminal"
```

Command reference: [`docs/cli.md`](docs/cli.md) · TUI: [`docs/tui.md`](docs/tui.md) · SSH: [`docs/ssh.md`](docs/ssh.md)

---

## Supported platforms

- **Runtime:** Windows 10 / 11, 64-bit (**x64** and **ARM64**)
- **Build:** MSVC (Visual Studio 2022 / 2026 Build Tools); clang-cl optional
- **Shells:** PowerShell, CMD, Git Bash, WSL (interop) — see [`docs/shells.md`](docs/shells.md)

---

## Build from source

Requirements: CMake 3.24+ and the MSVC C toolchain.

| Terminal | Command |
| -------- | ------- |
| **PowerShell** | `.\scripts\build.ps1` |
| **CMD** | `scripts\build.cmd` |
| **Git Bash / WSL** | `./scripts/build` |

```powershell
.\scripts\build.ps1 -Config Release
.\scripts\test.ps1 -Config Release
.\scripts\smoke.ps1 -Config Release
```

```bash
./scripts/build -Config Release
./scripts/test -Config Release
./build/Release/wintune.exe help
```

Do **not** run `./scripts/build.ps1` from Git Bash or WSL — use `./scripts/build`.

CMake directly:

```powershell
cmake -S . -B build
cmake --build build --config Release
```

Other helpers: `test` / `smoke` / `clean` / `package` / `lint` / `release` (`.ps1` in PowerShell, no extension in Bash).

---

## CI and releases

GitHub Actions on `main`: lint (`/W4` `/WX`), Debug + Release build, unit tests, CLI smoke.

Tag a semver release to publish portable ZIPs (and optional setup) to GitHub Releases:

```bash
git tag v0.4.0
git push origin v0.4.0
```

Local package:

```powershell
.\scripts\release.ps1 -Version 0.4.0
```

Details: [`docs/ci.md`](docs/ci.md) · [`docs/packaging.md`](docs/packaging.md) · [`docs/winget.md`](docs/winget.md) · [`docs/signing.md`](docs/signing.md)

---

## Usage notes

### Live dashboard (`tui`)

```powershell
wintune tui
wintune tui --interval 2000
wintune tui --safe-terminal    # ASCII + no color (SSH / unknown terminals)
```

Keys: `q` quit, `r` refresh, `o` overview, `d` disk, `m` memory, `n` network, `p` power, `s` services, `?` help. Read-only; restores the terminal on exit.

### Reports and JSON

```powershell
wintune report
wintune report --format json --output report.json
wintune commands --json        # name / mutates / admin for scripting
```

Almost every public command supports `--json` and often `--output` (atomic UTF-8 write). Scan documents use a stable schema with per-section `available` flags — see [`docs/json-schema.md`](docs/json-schema.md).

### Safety principles

- Read-only commands never modify the system and avoid requiring admin.
- Mutating commands require confirmation unless `--yes` is passed.
- Dangerous actions are blocked even with `--yes`.
- Changes write rollback metadata where practical (`%LOCALAPPDATA%\WinTune\rollback`).

---

## Project status

**v0.4.0** ships the full CLI, TUI, optional service and tray, boot/fleet tooling, packaging, winget, and release automation (phases **0–157**).

| Area | Highlights |
| ---- | ---------- |
| Core | `scan`, `top`, `doctor`, `recommend`, `report` |
| Inventories | `startup`, `services`, `tasks`, updates, blockers |
| Live UX | `tui`, `top --watch`, optional tray |
| Apply | Power / startup / task actions + `rollback` |
| Depth | Boot ETW, fleet packs (local only), storage/memory signals |
| Distribute | Portable ZIP, winget `WinTune.WinTune`, optional signing |

Phase-by-phase history: [`docs/milestones.md`](docs/milestones.md) · catalog: [`docs/roadmap.md`](docs/roadmap.md)

### Current limitations (short)

- Mutating apply covers power, startup disable/delay, and task disable/delay; many findings stay advisory. Preview with `apply --dry-run`.
- `startup` toggles StartupApproved (like Task Manager); it does not delete Run values. HKLM needs admin.
- Boot analysis may need elevation on some machines; `scan`/`doctor` continue without it.
- `services restart` refuses critical/security services and is not a true process-level undo.
- `tui` is keyboard-only and does not apply changes from the dashboard.

More detail: [`docs/apply.md`](docs/apply.md) · [`docs/boot.md`](docs/boot.md) · [`docs/safety.md`](docs/safety.md)

---

## Documentation

| Doc | Topic |
| --- | ----- |
| [`docs/safety.md`](docs/safety.md) | What WinTune will and will not do |
| [`docs/cli.md`](docs/cli.md) | Command reference |
| [`docs/tui.md`](docs/tui.md) | Terminal dashboard |
| [`docs/ssh.md`](docs/ssh.md) | Remote / OpenSSH usage |
| [`docs/architecture.md`](docs/architecture.md) | Code layers |
| [`docs/metrics.md`](docs/metrics.md) | What is measured |
| [`docs/boot.md`](docs/boot.md) | Boot / login analysis |
| [`docs/tasks.md`](docs/tasks.md) | Scheduled tasks |
| [`docs/updates.md`](docs/updates.md) | Windows Update / reboot readiness |
| [`docs/blockers.md`](docs/blockers.md) | Restart Manager blockers |
| [`docs/packaging.md`](docs/packaging.md) | ZIP, PATH, installer |
| [`docs/winget.md`](docs/winget.md) | WinGet package |
| [`docs/release-checklist.md`](docs/release-checklist.md) | Pre-tag checklist |
| [`docs/milestones.md`](docs/milestones.md) | Phases 54–157 |
| [`docs/roadmap.md`](docs/roadmap.md) | Full roadmap |

---

## License

Released under the MIT License. See [`LICENSE`](LICENSE).
