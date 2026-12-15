# Apply and rollback

WinTune separates **diagnostics** (`scan`, `recommend`, `doctor`) from **mutating
actions** (`apply`, `power --set`, `startup disable`, etc.). The one doctor
exception is opt-in `doctor --plan --next`, which runs a single allow-listed
apply for the first reversible plan step. Every automatic change is explainable,
confirmed by default, and recorded for rollback when practical.

## Central action map

Recommendation IDs are mapped to handlers in `src/actions/action_map.c` — a
single source of truth for what `wintune apply` can execute.

| Recommendation ID | Kind | Notes |
|-------------------|------|-------|
| `WT-POWER-001` | Switch to High performance | Rollback restores previous GUID |
| `WT-POWER-002` | Switch to Balanced | Rollback restores previous GUID |
| `WT-POWER-MODE-001` | Windows 11 slider → Best performance | Current source only; rollback restores prior mode GUID |
| `WT-POWER-MODE-002` | Windows 11 slider → Balanced | Current source only; rollback restores prior mode GUID |
| `WT-STARTUP-001` | Disable startup entry (measured impact) | Requires target startup id; same StartupApproved path as disable |
| `WT-STARTUP-002` | Delay startup entry (high impact) | Requires target startup id; same StartupApproved delay path (default 30 s) |
| `WT-STARTUP-DISABLE` | Disable startup entry | Requires target startup id |
| `WT-STARTUP-DELAY` | Delay startup entry | Requires target id; default 30 s |
| `WT-TASK-DISABLE` | Disable logon/boot task | Requires task id |
| `WT-TASK-DELAY` | Delay logon task | Requires task id; default 30 s |

Advisory recommendations (`WT-MEMORY-001`, `WT-DISK-*`, `WT-CPU-001`,
`WT-BOOT-*`, `WT-UPDATE-*`, `WT-BLOCKER-001`, …) explain what was measured but
have **no automatic apply**. `wintune apply` returns a clear message pointing
you to the suggested command in `wintune recommend`.

Scan-time recommendations `WT-STARTUP-001` (when correlated) and
`WT-STARTUP-002` include a full `wintune apply …` command with the target id.
`WT-TASK-001` still points at `WT-TASK-DELAY`. Apply never guesses a startup
target when the id is missing.

## Examples

```powershell
# Preview first (no mutation, no rollback file)
wintune apply WT-POWER-001 --dry-run
wintune apply WT-POWER-001 --dry-run --json
wintune startup disable "HKCU\Run:OneDrive" --dry-run

# Power (no extra arguments)
wintune apply WT-POWER-001
wintune apply WT-POWER-001 --yes

# Startup / tasks (target id as second argument — required, never guessed)
wintune apply WT-STARTUP-001 "HKCU\Run:OneDrive"
wintune apply WT-STARTUP-002 "HKCU\Run:Docker Desktop" --seconds 30
wintune apply WT-STARTUP-DISABLE "HKCU\Run:OneDrive"
wintune apply WT-STARTUP-DELAY "HKCU\Run:Docker Desktop" --seconds 45
wintune apply WT-TASK-DELAY "task:\Vendor\App" --seconds 30

# Over SSH (non-interactive — use --yes)
ssh user@host "wintune apply WT-POWER-001 --yes"
```

## Dry-run / preview

`--dry-run` (alias `--preview`) shows the exact change and the rollback payload
that **would** be written, without touching power schemes, registry, Task
Scheduler, or rollback files.

```powershell
wintune apply WT-POWER-001 --dry-run
wintune apply WT-STARTUP-DISABLE "HKCU\Run:App" --dry-run --json
wintune startup disable "HKCU\Run:App" --dry-run
wintune power --set performance --dry-run
```

Preview fields:

| Field | Meaning |
|-------|---------|
| `would_mutate` | Whether apply would change the system |
| `previous_value` / `new_value` | Same encoding as a rollback record |
| `requires_admin` | Whether elevation would be needed |
| `blocked` | Action would be refused (protected/advisory) |
| `rollback` | Nested body matching an on-disk rollback record (Phase 93); `null` when unavailable. `id` / `timestamp_utc` / `rollback_command` stay null until a real apply |

Startup disable/delay confirms and dry-run summaries also include publisher,
path, and measured login impact (Phase 88).

Dry-run always stays local (it does not require `--via-service`).

List startup and task ids with `wintune startup` and `wintune startup --include-tasks`.

## Service-based apply

When the WinTune Windows Service is installed and running, add `--via-service`
so privileged changes run inside the elevated service process:

```powershell
wintune apply WT-POWER-001 --via-service --yes
wintune apply WT-STARTUP-DISABLE "HKLM\Run:App" --via-service --yes
```

If the pipe is unreachable, WinTune fails with a clear error instead of
attempting UAC bypass.

## Rollback

Successful mutating actions write JSON records under:

- `%ProgramData%\WinTune\rollback\` (machine-wide / admin actions)
- `%LOCALAPPDATA%\WinTune\rollback\` (per-user actions)

```powershell
wintune rollback list
wintune rollback list --json
wintune rollback apply 20260611-143022-123
wintune rollback apply 20260611-143022-123 --yes
wintune rollback last
wintune rollback last --yes
```

Each record includes `action_id` (recommendation or target id), `action_type`,
`previous_value`, `new_value`, `confirmed_by` (`interactive` or `--yes`,
Phase 96), and a suggested `rollback_command`.

Supported rollback types:

| `action_type` | Undo behavior |
|---------------|---------------|
| `power_plan_change` | Restore previous power scheme GUID |
| `power_mode_change` | Restore previous Windows 11 power-mode slider (`AC\|guid` / `DC\|guid`) |
| `startup_approved` | Restore previous StartupApproved flag |
| `startup_delay` | Restore previous delay / enabled state |
| `task_enabled` | Re-enable or disable task |
| `task_delay` | Restore previous logon delay |
| `service_restart` | **Audit only** — lists pre/post state+PID; `rollback apply` explains that a restart cannot restore the prior process and takes no action |

Successful `wintune services restart <name>` writes a `service_restart` record
(`previous_value` / `new_value` = `Name|State|Pid`). Critical/security services
(Defender, firewall, Windows Update, SCM core, etc.) remain refused.

## Safety

- Dangerous actions (disable Defender, firewall, etc.) are never in the action map.
- Microsoft / security startup entries and protected scheduled tasks are refused.
- Even `--yes` cannot override these blocks.
