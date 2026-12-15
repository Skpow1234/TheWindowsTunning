# WinTune over SSH

WinTune is designed to be SSH-friendly. It does **not** ship its own SSH
server — it works through the standard **Windows OpenSSH Server** by being a
well-behaved terminal program.

---

## Expected Remote Usage

```bash
ssh user@windows-machine "wintune scan"
ssh user@windows-machine "wintune scan --json --schema-version 2"
ssh user@windows-machine "wintune doctor --fail-on high"   # exit 15 on high
ssh user@windows-machine "wintune recommend --json"
ssh user@windows-machine "wintune report --format json --output report.json"
ssh user@windows-machine "wintune top --watch"          # falls back to snapshot
ssh -t user@windows-machine "wintune tui --safe-terminal"
```

See [`fleet.md`](fleet.md) for multi-host loops, Ansible, and `fleet pack` /
`fleet diff` (local-only; no upload).

The CLI and TUI avoid assumptions that only hold in a local Windows Terminal
session.

---

## Session Detection

WinTune detects how it is running:

| Signal | Meaning |
| ------ | ------- |
| stdout not a console | Piped/redirected output (typical `ssh host "cmd"`) |
| stdin not a console | Non-interactive (no prompts) |
| `SSH_CONNECTION` / `SSH_CLIENT` | Remote OpenSSH session |

Helpers:

- `wt_session_is_interactive()` — both stdin and stdout are consoles (full TUI,
  `--watch`, confirmation prompts).
- `wt_session_is_remote()` — SSH environment detected.

JSON documents include a `session` object:

```json
"session": {
  "interactive": false,
  "remote": true,
  "elevated": false
}
```

This helps automation decide whether mutating commands can prompt or need
`--yes`.

---

## SSH-Friendly Behavior

- **No GUI prompts** — mutating commands confirm on stdin or require `--yes`.
- **No UAC bypass** — elevation must come from the shell/session.
- **No mouse** — TUI is keyboard-only.
- **Piped stdout** — ANSI colors disabled automatically; no escape sequences on
  stdout unless interactive.
- **`--json`** — stdout is JSON only; incidental hints go to stderr and are
  suppressed in JSON mode where possible.
- **`--safe-terminal`** — ASCII bars, compact chrome, clearer labels; recommended
  for SSH TUI. Equivalent layout: `--theme ssh`.
- **`--theme high-contrast`** — bright utilization colors; may be combined with
  `--safe-terminal` for accessible SSH sessions.
- **Remote PTY sessions** — when SSH is detected and the session is interactive,
  WinTune auto-enables conservative rendering (same as `--safe-terminal`).

---

## Non-Interactive Commands

When stdin/stdout are not both interactive (common for `ssh host "wintune …"`):

- `top --watch` falls back to a single snapshot (silent in `--json` mode).
- `tui` is refused with hints for `scan --json` or `ssh -t … tui --safe-terminal`.
- Mutating commands refuse unless `--yes` is passed.

Example:

```bash
ssh user@host "wintune apply WT-POWER-001 --yes"
```

---

## Admin / Elevation over SSH

Mutating commands that need admin print a standard message:

```text
This action requires administrator privileges.
Over SSH, run from an elevated PowerShell or CMD session.
```

WinTune never attempts UAC bypass or credential tricks. Future privileged
remote workflows use the local **WinTune Windows Service** and secure IPC
(`wintune service install`, `--via-service`). See [`service.md`](service.md).

**Boot analysis (`wintune boot analyze`)** reads the Diagnostic-Performance
event log. On some hosts this returns access denied unless the SSH session is
elevated or the WinTune service is running. `scan --json` / `doctor --json`
still succeed with `"boot": { "available": false }` locally; use
`scan --json --via-service` for elevated boot metrics. See
[`boot.md`](boot.md#admin-requirements).

---

## JSON for Remote Automation

JSON mode is the recommended interface for scripted remote diagnostics:

```bash
ssh user@host "wintune scan --json"   > host-scan.json
ssh user@host "wintune doctor --json" > host-doctor.json
```

Rules:

- **stdout** — JSON only (no banners, colors, or progress text).
- **stderr** — errors and optional human hints (suppressed for non-fatal notes
  in JSON mode).
- **Partial failures** — encoded inside JSON (`"available": false` per section).

Always flush explicitly at process exit so piped SSH sessions never drop output.

## Exit codes and error JSON (Phase 17)

WinTune uses stable exit codes (0, 2, 10–14, 20–21) for scripting. Use
`--json-errors` with `--json` so failures still produce parseable stdout:

```bash
ssh user@host "wintune apply WT-POWER-001 --json --json-errors --yes"
```

See [`json-schema.md`](json-schema.md) and [`fleet.md`](fleet.md) for the full
table and batch examples.

---

## Validation Checklist

```bash
ssh user@host "wintune scan"
ssh user@host "wintune scan --json"
ssh user@host "wintune top --watch"
ssh user@host "wintune top --watch --json"
ssh -t user@host "wintune tui --safe-terminal"
```

Expected:

1. Text scan over SSH prints plain line-oriented output.
2. JSON scan is valid JSON with a `session` block.
3. `top --watch` over one-shot SSH prints one table (no hang).
4. TUI over `ssh -t` works with ASCII/safe rendering.
