# Fleet and automation

WinTune is **local-first**: no cloud account, no telemetry upload, no central
server. Phase 17 adds stable exit codes, versioned JSON, and batch-friendly
output for homelab and small IT teams running diagnostics over SSH.

**JSON schema:** default **`2.0.0`** (Phase 47) with `schema_compat_min` /
`document` envelope fields. Pin legacy envelopes with
`--schema-version 1` during the deprecation window (removed in Phase 156). See
[`json-schema.md`](json-schema.md) and [`json-changelog.md`](json-changelog.md).

See also: [`ssh.md`](ssh.md).

---

## Quick patterns

### Scan many hosts

```bash
mkdir -p reports
for h in host1 host2 host3; do
  ssh "admin@${h}" "wintune scan --json --compact-json" > "reports/${h}.json" \
    || echo "FAIL ${h} exit=$?" >&2
done
```

### Doctor with error JSON and `--fail-on`

When a host may fail (service missing, access denied), use `--json-errors` so
stdout is always valid JSON on failure. Gate CI/automation on severity with
`--fail-on high|critical` (exit **15** when matched):

```bash
ssh "admin@${h}" "wintune doctor --json --json-errors --fail-on high" \
  > "reports/${h}-doctor.json"
code=$?
case "$code" in
  0)  echo "${h}: clean" ;;
  15) echo "${h}: high finding (threshold)" ;;
  *)  jq -r '.error.message // "unknown"' "reports/${h}-doctor.json" ;;
esac
```

Schema 2 is the default (`schema_version: "2.0.0"`). Pin explicitly if needed:
`wintune scan --json --schema-version 2`.

### Exit code branching

```bash
ssh user@host "wintune apply WT-POWER-001 --yes"
case $? in
  0)  echo "ok" ;;
  10) echo "cancelled" ;;
  11) echo "needs elevation" ;;
  13) echo "blocked or advisory" ;;
  15) echo "fail-on threshold" ;;
  *)  echo "other failure" ;;
esac
```

| Code | Meaning |
|------|---------|
| 0 | Success |
| 2 | Usage error |
| 10 | Cancelled |
| 11 | Access denied |
| 12 | Not found |
| 13 | Not supported / blocked |
| 14 | Timeout |
| 15 | Threshold (`doctor --fail-on`) |
| 20 | General error |
| 21 | Not implemented |

---

## PowerShell loop

```powershell
$hosts = @("srv1", "srv2", "srv3")
New-Item -ItemType Directory -Force -Path reports | Out-Null

foreach ($h in $hosts) {
    $out = "reports\$h-scan.json"
    ssh "admin@$h" "wintune scan --json --compact-json" | Set-Content -Encoding utf8 $out
    if ($LASTEXITCODE -ne 0) {
        Write-Warning "$h scan failed with exit $LASTEXITCODE"
    }
}
```

---

## Ansible ad-hoc

```yaml
# playbook snippet — schema 2 JSON by default
- name: WinTune doctor each Windows host
  hosts: windows
  gather_facts: false
  tasks:
    - name: Run wintune doctor (fail-on high → rc 15)
      ansible.windows.win_shell: >
        wintune doctor --json --compact-json --json-errors --fail-on high
        --schema-version 2
      register: wintune_doctor
      failed_when: wintune_doctor.rc not in [0, 15]
      changed_when: false

    - name: Save report locally
      delegate_to: localhost
      copy:
        content: "{{ wintune_doctor.stdout }}"
        dest: "reports/{{ inventory_hostname }}.json"
```

For mutating actions over Ansible, always pass `--yes` and expect exit `11` when
the task is not elevated.

---

## NDJSON sampling

Stream process snapshots for short monitoring windows (non-interactive SSH):

```bash
ssh user@host \
  "wintune top --watch --json --ndjson --duration 30000 --interval 5000" \
  > host-top.ndjson
```

Each line is a complete JSON document with `schema_version`, `processes`, and
`session`.

---

## Service-based fleet scans

When the WinTune service is installed on managed hosts:

```bash
ssh user@host "wintune scan --json --via-service"
ssh user@host "wintune apply WT-POWER-001 --via-service --yes"
```

See [`service.md`](service.md).

---

## What WinTune never does in fleet mode

- No default cloud upload or telemetry
- **No `fleet upload` command** — packs stay on disk (Phase 146)
- No hidden background agent unless the user installs the Windows Service
- No UAC bypass — elevation must come from the SSH session or service

Collect reports locally; aggregate with your own tools (`jq`, PowerShell,
Elastic, etc.).

---

## Fleet report pack (Phases 46, 141–145)

After collecting per-host JSON scans into a directory, bundle them locally.
Each input report must be **schema 2**; mixed schema 1 + 2 packs are rejected
with the offending file named.

```bash
wintune fleet pack --input reports/ --output fleet-pack.zip
wintune fleet pack --input reports/ --output fleet-pack.zip --redact
```

The ZIP is STORE-only (uncompressed) and contains:

| Entry | Purpose |
|-------|---------|
| `manifest.json` | Pack metadata, file list, per-file SHA-256 |
| `CHECKSUMS.sha256` | `sha256sum`-style lines for each report |
| `reports/<name>.json` | Scan JSON (redacted copies when `--redact`) |

A host summary CSV is written **beside** the ZIP (`fleet-pack.csv`).

```bash
# Automation-friendly result
wintune fleet pack --input reports/ --output fleet-pack.zip --json

# Compare two packs (hosts whose high/critical findings changed)
wintune fleet diff --input fleet-old.zip --output fleet-new.zip
```

**Never:** cloud sync, telemetry upload, `fleet upload`, or mandatory phone-home.
