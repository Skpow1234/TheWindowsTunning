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

### Doctor with error JSON

When a host may fail (service missing, access denied), use `--json-errors` so
stdout is always valid JSON on failure:

```bash
ssh "admin@${h}" "wintune doctor --json --json-errors" > "reports/${h}-doctor.json"
code=$?
if [ "$code" -ne 0 ]; then
  jq -r '.error.message // "unknown"' "reports/${h}-doctor.json"
fi
```

### Exit code branching

```bash
ssh user@host "wintune apply WT-POWER-001 --yes"
case $? in
  0)  echo "ok" ;;
  10) echo "cancelled" ;;
  11) echo "needs elevation" ;;
  13) echo "blocked or advisory" ;;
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
# playbook snippet
- name: WinTune scan each Windows host
  hosts: windows
  gather_facts: false
  tasks:
    - name: Run wintune scan
      ansible.windows.win_shell: >
        wintune scan --json --compact-json --json-errors
      register: wintune_scan
      failed_when: wintune_scan.rc not in [0]
      changed_when: false

    - name: Save report locally
      delegate_to: localhost
      copy:
        content: "{{ wintune_scan.stdout }}"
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
- No hidden background agent unless the user installs the Windows Service
- No UAC bypass — elevation must come from the SSH session or service

Collect reports locally; aggregate with your own tools (`jq`, PowerShell,
Elastic, etc.).

---

## Fleet report pack (Phase 46)

After collecting per-host JSON scans into a directory, bundle them locally:

```bash
wintune fleet pack --input reports/ --output fleet-pack.zip
```

The ZIP is STORE-only (uncompressed) and contains:

| Entry | Purpose |
|-------|---------|
| `manifest.json` | Pack metadata, file list, per-file SHA-256 |
| `CHECKSUMS.sha256` | `sha256sum`-style lines for each report |
| `reports/<name>.json` | Original scan JSON files |

WinTune prints the ZIP SHA-256 when done. Nothing is uploaded.

```bash
# Automation-friendly result
wintune fleet pack --input reports/ --output fleet-pack.zip --json
```

**Never:** cloud sync, telemetry upload, or mandatory phone-home.
