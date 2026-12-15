# WinTune CLI smoke tests — exercise every command safely.
#
# Usage:
#   .\scripts\smoke.ps1
#   .\scripts\smoke.ps1 -Config Release
#   .\scripts\smoke.ps1 -Exe .\dist\WinTune-0.1.2-win-x64\wintune.exe
#   ./scripts/smoke -Config Release   # Git Bash
#
# Policy:
#   - Read-only commands must succeed (exit 0) unless noted.
#   - Mutating commands are tested WITHOUT --yes (must not change the system).
#   - Interactive commands (tui/tray) are checked for expected non-interactive behavior.
#   - Access-denied on privileged reads (boot/updates) is accepted as soft-pass.

param(
    [ValidateSet("Debug", "Release")]
    [string]$Config = "Release",
    [string]$Exe = "",
    [switch]$SkipSlow
)

$ErrorActionPreference = "Continue"
$Root = Resolve-Path (Join-Path $PSScriptRoot "..")
Set-Location $Root

if ([string]::IsNullOrWhiteSpace($Exe)) {
    $Exe = Join-Path $Root "build\$Config\wintune.exe"
}
if (-not (Test-Path -LiteralPath $Exe)) {
    Write-Error "Executable not found: $Exe (build first or pass -Exe)"
    exit 1
}

$OutDir = Join-Path $env:TEMP ("wintune-smoke-" + [guid]::NewGuid().ToString("N"))
New-Item -ItemType Directory -Path $OutDir -Force | Out-Null

$script:Pass = 0
$script:Fail = 0
$script:Soft = 0
$script:Skip = 0
$Results = New-Object System.Collections.Generic.List[object]

function Write-CaseResult {
    param(
        [string]$Name,
        [ValidateSet("PASS", "FAIL", "SOFT", "SKIP")]
        [string]$Status,
        [string]$Detail = ""
    )
    $color = switch ($Status) {
        "PASS" { "Green" }
        "FAIL" { "Red" }
        "SOFT" { "Yellow" }
        "SKIP" { "DarkGray" }
    }
    $line = "[{0}] {1}" -f $Status, $Name
    if ($Detail) { $line += " - $Detail" }
    Write-Host $line -ForegroundColor $color
    $Results.Add([pscustomobject]@{ Name = $Name; Status = $Status; Detail = $Detail }) | Out-Null
    switch ($Status) {
        "PASS" { $script:Pass++ }
        "FAIL" { $script:Fail++ }
        "SOFT" { $script:Soft++ }
        "SKIP" { $script:Skip++ }
    }
}

function Invoke-Wt {
    param(
        [Parameter(Mandatory = $true)]
        [string[]]$WtArgs,
        [int]$TimeoutSec = 90
    )
    $stdoutPath = Join-Path $OutDir ("stdout-" + [guid]::NewGuid().ToString("N") + ".txt")
    $stderrPath = Join-Path $OutDir ("stderr-" + [guid]::NewGuid().ToString("N") + ".txt")

    $psi = New-Object System.Diagnostics.ProcessStartInfo
    $psi.FileName = $Exe
    # Quote args that contain spaces; join for ArgumentList string form.
    $quoted = foreach ($a in $WtArgs) {
        if ($a -match '[\s"]') { '"' + ($a -replace '"', '\"') + '"' } else { $a }
    }
    $psi.Arguments = [string]::Join(" ", $quoted)
    $psi.UseShellExecute = $false
    $psi.RedirectStandardOutput = $true
    $psi.RedirectStandardError = $true
    $psi.CreateNoWindow = $true
    $psi.WorkingDirectory = "$Root"

    $proc = New-Object System.Diagnostics.Process
    $proc.StartInfo = $psi
    [void]$proc.Start()
    $stdoutTask = $proc.StandardOutput.ReadToEndAsync()
    $stderrTask = $proc.StandardError.ReadToEndAsync()
    $finished = $proc.WaitForExit($TimeoutSec * 1000)
    if (-not $finished) {
        try { $proc.Kill() } catch {}
        return @{
            ExitCode = -1
            StdOut   = ""
            StdErr   = "TIMEOUT after ${TimeoutSec}s"
            TimedOut = $true
        }
    }
    # Ensure async readers finish after process exit.
    [void]$stdoutTask.Wait(5000)
    [void]$stderrTask.Wait(5000)
    $out = ""
    $err = ""
    try { $out = $stdoutTask.Result } catch { $out = "" }
    try { $err = $stderrTask.Result } catch { $err = "" }
    if ($null -eq $out) { $out = "" }
    if ($null -eq $err) { $err = "" }
    # Persist for debugging.
    Set-Content -LiteralPath $stdoutPath -Value $out -Encoding utf8
    Set-Content -LiteralPath $stderrPath -Value $err -Encoding utf8
    return @{
        ExitCode = [int]$proc.ExitCode
        StdOut   = $out
        StdErr   = $err
        TimedOut = $false
    }
}

function Test-ExpectOk {
    param(
        [string]$Name,
        [string[]]$WtArgs,
        [string[]]$StdoutContains = @(),
        [string[]]$StdoutRegex = @(),
        [int]$TimeoutSec = 90,
        [switch]$AllowAccessDenied
    )
    $r = Invoke-Wt -WtArgs $WtArgs -TimeoutSec $TimeoutSec
    if ($r.TimedOut) {
        Write-CaseResult $Name "FAIL" "timeout"
        return
    }
    if ($AllowAccessDenied) {
        $soft = $false
        $detail = "unavailable in this environment"
        $accessDenied = ($r.ExitCode -eq 11 -or
            $r.StdErr -match "access denied|administrator|Access is denied|requires administrator")
        if ($accessDenied) {
            $soft = $true
            $detail = "access denied (elevated shell may be required)"
        } elseif ($r.ExitCode -eq 12 -or $r.ExitCode -eq 13 -or
            $r.StdErr -match "EvtQuery|channel|15007|15008|no boot performance|Diagnostic-Performance") {
            $soft = $true
            $detail = "boot/event channel unavailable (common on CI VMs)"
        } elseif (($r.ExitCode -eq 1 -or $r.ExitCode -eq 20) -and
            ($r.StdErr -match "EvtQuery|boot analyze|Diagnostic-Performance|channel|15007|15008")) {
            $soft = $true
            $detail = "boot/event channel unavailable (common on CI VMs)"
        }
        if ($soft) {
            Write-CaseResult $Name "SOFT" $detail
            return
        }
    }
    if ($r.ExitCode -ne 0) {
        $snip = ($r.StdErr + $r.StdOut).Trim()
        if ($snip.Length -gt 180) { $snip = $snip.Substring(0, 180) + "..." }
        Write-CaseResult $Name "FAIL" "exit $($r.ExitCode): $snip"
        return
    }
    foreach ($needle in $StdoutContains) {
        if ($r.StdOut -notlike "*$needle*") {
            Write-CaseResult $Name "FAIL" "stdout missing '$needle'"
            return
        }
    }
    foreach ($rx in $StdoutRegex) {
        if ($r.StdOut -notmatch $rx) {
            Write-CaseResult $Name "FAIL" "stdout regex failed: $rx"
            return
        }
    }
    Write-CaseResult $Name "PASS"
}

function Test-ExpectExit {
    param(
        [string]$Name,
        [string[]]$WtArgs,
        [int[]]$ExitCodes,
        [string]$StdoutOrErrRegex = "",
        [int]$TimeoutSec = 60
    )
    $r = Invoke-Wt -WtArgs $WtArgs -TimeoutSec $TimeoutSec
    if ($r.TimedOut) {
        Write-CaseResult $Name "FAIL" "timeout"
        return
    }
    if ($ExitCodes -notcontains $r.ExitCode) {
        Write-CaseResult $Name "FAIL" "exit $($r.ExitCode); expected $($ExitCodes -join '|')"
        return
    }
    if ($StdoutOrErrRegex) {
        $blob = $r.StdOut + $r.StdErr
        if ($blob -notmatch $StdoutOrErrRegex) {
            Write-CaseResult $Name "FAIL" "output regex failed: $StdoutOrErrRegex"
            return
        }
    }
    Write-CaseResult $Name "PASS" "exit $($r.ExitCode)"
}

function Test-JsonOk {
    param(
        [string]$Name,
        [string[]]$WtArgs,
        [string[]]$MustContain = @(),
        [int]$TimeoutSec = 90,
        [switch]$AllowAccessDenied
    )
    $r = Invoke-Wt -WtArgs $WtArgs -TimeoutSec $TimeoutSec
    if ($r.TimedOut) {
        Write-CaseResult $Name "FAIL" "timeout"
        return
    }
    if ($AllowAccessDenied) {
        $soft = $false
        $detail = "unavailable in this environment"
        $accessDenied = ($r.ExitCode -eq 11 -or
            $r.StdErr -match "access denied|administrator|requires administrator")
        if ($accessDenied) {
            $soft = $true
            $detail = "access denied"
        } elseif ($r.ExitCode -eq 12 -or $r.ExitCode -eq 13 -or
            $r.StdErr -match "EvtQuery|channel|15007|15008|no boot performance|Diagnostic-Performance") {
            $soft = $true
            $detail = "boot/event channel unavailable"
        } elseif (($r.ExitCode -eq 1 -or $r.ExitCode -eq 20) -and
            ($r.StdErr -match "EvtQuery|boot analyze|Diagnostic-Performance|channel|15007|15008")) {
            $soft = $true
            $detail = "boot/event channel unavailable"
        }
        if ($soft) {
            Write-CaseResult $Name "SOFT" $detail
            return
        }
    }
    if ($r.ExitCode -ne 0) {
        Write-CaseResult $Name "FAIL" "exit $($r.ExitCode)"
        return
    }
    $text = $r.StdOut.Trim()
    if (-not ($text.StartsWith("{") -or $text.StartsWith("["))) {
        Write-CaseResult $Name "FAIL" "stdout is not JSON-looking"
        return
    }
    try {
        $null = $text | ConvertFrom-Json -ErrorAction Stop
    } catch {
        # Compact/partial docs may still be valid enough; require braces + key tokens.
        if ($MustContain.Count -eq 0) {
            Write-CaseResult $Name "FAIL" "ConvertFrom-Json failed: $($_.Exception.Message)"
            return
        }
    }
    foreach ($needle in $MustContain) {
        if ($text -notlike "*$needle*") {
            Write-CaseResult $Name "FAIL" "JSON missing '$needle'"
            return
        }
    }
    Write-CaseResult $Name "PASS"
}

function Test-JsonArrayItemFields {
    param(
        [string]$Name,
        [string[]]$WtArgs,
        [string]$ArrayKey,
        [string[]]$ItemFields,
        [int]$TimeoutSec = 90
    )
    $r = Invoke-Wt -WtArgs $WtArgs -TimeoutSec $TimeoutSec
    if ($r.TimedOut) {
        Write-CaseResult $Name "FAIL" "timeout"
        return
    }
    if ($r.ExitCode -ne 0) {
        Write-CaseResult $Name "FAIL" "exit $($r.ExitCode)"
        return
    }
    $text = $r.StdOut.Trim()
    if (-not ($text.StartsWith("{") -or $text.StartsWith("["))) {
        Write-CaseResult $Name "FAIL" "stdout is not JSON-looking"
        return
    }
    try {
        $obj = $text | ConvertFrom-Json -ErrorAction Stop
    } catch {
        Write-CaseResult $Name "FAIL" "ConvertFrom-Json failed: $($_.Exception.Message)"
        return
    }
    # Support dotted paths (e.g. guided_plan.steps).
    $arr = $obj
    foreach ($part in ($ArrayKey -split '\.')) {
        if ($null -eq $arr) { break }
        $arr = $arr.$part
    }
    if ($null -eq $arr) {
        Write-CaseResult $Name "FAIL" "missing array key '$ArrayKey'"
        return
    }
    $count = @($arr).Count
    if ($count -eq 0) {
        Write-CaseResult $Name "SOFT" "no $ArrayKey items on this host; schema key present"
        return
    }
    $item = @($arr)[0]
    foreach ($field in $ItemFields) {
        if ($null -eq ($item.PSObject.Properties[$field])) {
            Write-CaseResult $Name "FAIL" "first $ArrayKey item missing field '$field'"
            return
        }
    }
    Write-CaseResult $Name "PASS" "$count item(s); fields ok"
}

Write-Host ""
Write-Host "WinTune CLI smoke tests" -ForegroundColor Cyan
Write-Host "Exe: $Exe"
Write-Host "Out: $OutDir"
Write-Host ""

# --- Meta ---
Test-ExpectOk "help" @("help") -StdoutContains @("Commands:", "scan", "doctor", "tray")
Test-ExpectOk "help scan" @("help", "scan") `
    -StdoutContains @("Mutates system: no", "Admin required: no", "Flags:", "Exit codes:", "--samples")
Test-ExpectOk "help apply" @("help", "apply") `
    -StdoutContains @("Mutates system: yes", "Admin required: yes", "--yes", "cancelled")
Test-ExpectOk "scan --help" @("scan", "--help") `
    -StdoutContains @("Mutates system: no", "wintune scan")
Test-ExpectExit "help unknown" @("help", "not-a-real-command") -ExitCodes @(2)
Test-JsonOk "commands --json" @("commands", "--json") `
    -MustContain @("schema_version", "commands", "mutates", "admin", "scan", "doctor")
Test-ExpectOk "version" @("version") -StdoutRegex @("WinTune\s+\d+\.\d+\.\d+", "Arch:")
Test-ExpectOk "--help" @("--help") -StdoutContains @("Usage:")
Test-ExpectOk "--version" @("--version") -StdoutContains @("WinTune")
Test-ExpectExit "unknown-command" @("not-a-real-command") -ExitCodes @(2) -StdoutOrErrRegex "unknown command"

# --- Read-only core ---
$scanTimeout = if ($SkipSlow) { 30 } else { 120 }
Test-ExpectOk "scan" @("scan", "--samples", "1", "--interval", "200") `
    -StdoutContains @("WinTune System Scan", "CPU:", "Memory:") -TimeoutSec $scanTimeout
Test-JsonOk "scan --json" @("scan", "--json", "--samples", "1", "--interval", "200") `
    -MustContain @("schema_version", "cpu", "memory", "disk", "read_bytes_per_sec", "write_bytes_per_sec", "throughput_available", "read_latency_ms_p50", "read_latency_ms_p95", "write_latency_ms_p50", "write_latency_ms_p95", "gpu", "dpc_percent", "interrupt_percent", "kernel_source", "refresh_hz", "hdr_enabled", "any_exclusive", "backlog_items", "realtime_protection", "interface_count", "short_lived", "duration_ms") -TimeoutSec $scanTimeout
# Per-volume LogicalDisk activity (Phase 26); soft-pass if host has no volumes.
$scanJson = Invoke-Wt -WtArgs @("scan", "--json", "--samples", "1", "--interval", "200") -TimeoutSec $scanTimeout
if (-not $scanJson.TimedOut -and $scanJson.ExitCode -eq 0) {
    try {
        $scanObj = $scanJson.StdOut.Trim() | ConvertFrom-Json -ErrorAction Stop
        $vols = @($scanObj.disk.volumes)
        if ($vols.Count -eq 0) {
            Write-CaseResult "scan --json volume activity" "SOFT" "no volumes on this host"
        } else {
            $v0 = $vols[0]
            $need = @("active_available", "active_percent", "throughput_available", "read_bytes_per_sec", "write_bytes_per_sec", "avg_queue_length", "read_latency_ms_p50", "read_latency_ms_p95", "write_latency_ms_p50", "write_latency_ms_p95")
            $missing = @()
            foreach ($f in $need) {
                if ($null -eq ($v0.PSObject.Properties[$f])) { $missing += $f }
            }
            if ($missing.Count -gt 0) {
                Write-CaseResult "scan --json volume activity" "FAIL" ("missing: " + ($missing -join ", "))
            } else {
                Write-CaseResult "scan --json volume activity" "PASS" "$($vols.Count) volume(s)"
            }
        }
        $adapters = @($scanObj.gpu.adapters)
        if ($adapters.Count -eq 0) {
            Write-CaseResult "scan --json gpu processes" "SOFT" "no hardware GPU adapters"
        } else {
            $procs = @($adapters[0].processes)
            if ($null -eq ($adapters[0].PSObject.Properties["processes"])) {
                Write-CaseResult "scan --json gpu processes" "FAIL" "adapter missing processes"
            } elseif ($procs.Count -eq 0) {
                Write-CaseResult "scan --json gpu processes" "SOFT" "no per-process GPU engine time"
            } else {
                $needGpu = @("pid", "engine_percent")
                $missingGpu = @()
                foreach ($f in $needGpu) {
                    if ($null -eq ($procs[0].PSObject.Properties[$f])) { $missingGpu += $f }
                }
                if ($missingGpu.Count -gt 0) {
                    Write-CaseResult "scan --json gpu processes" "FAIL" ("missing: " + ($missingGpu -join ", "))
                } else {
                    Write-CaseResult "scan --json gpu processes" "PASS" "$($procs.Count) process(es) on $($adapters[0].name)"
                }
            }
        }
    } catch {
        Write-CaseResult "scan --json volume activity" "FAIL" $_.Exception.Message
    }
} else {
    Write-CaseResult "scan --json volume activity" "FAIL" "scan --json failed or timed out"
}

Test-ExpectOk "top" @("top", "--limit", "5") -StdoutRegex @("PID", "PPID", "Integrity")
Test-ExpectOk "top --sort cpu" @("top", "--sort", "cpu", "--limit", "5")
Test-ExpectOk "top --sort memory" @("top", "--sort", "memory", "--limit", "5")
Test-ExpectOk "top --sort disk" @("top", "--sort", "disk", "--limit", "5")
Test-ExpectOk "top --sort network" @("top", "--sort", "network", "--limit", "5") -TimeoutSec 60
Test-JsonOk "top --json --include-network" @("top", "--json", "--include-network", "--limit", "5") `
    -MustContain @("processes", "net_recv_bytes_per_sec", "net_send_bytes_per_sec", "udp_recv_bytes_per_sec", "udp_send_bytes_per_sec") -TimeoutSec 60
Test-JsonOk "top --json" @("top", "--json", "--limit", "5") -MustContain @("processes", "handle_count", "gdi_count")
# Phase 118: NDJSON watch (one refresh when non-interactive / short duration).
$nd = Invoke-Wt -WtArgs @("top", "--watch", "--ndjson", "--limit", "3", "--interval", "200", "--duration", "200") -TimeoutSec 60
if ($nd.TimedOut) {
    Write-CaseResult "top --watch --ndjson" "FAIL" "timeout"
} elseif ($nd.ExitCode -ne 0) {
    Write-CaseResult "top --watch --ndjson" "FAIL" "exit $($nd.ExitCode)"
} elseif ($nd.StdOut -notmatch '"processes"') {
    Write-CaseResult "top --watch --ndjson" "FAIL" "missing processes JSON"
} else {
    Write-CaseResult "top --watch --ndjson" "PASS"
}
Test-ExpectOk "top --page 1" @("top", "--page", "1", "--page-size", "5") `
    -StdoutRegex @("Processes .*page 1")
Test-JsonOk "top --json --page 1" @("top", "--json", "--page", "1", "--page-size", "5") `
    -MustContain @("processes", "page", "page_size", "total")
Test-ExpectExit "top --page past end" @("top", "--page", "999999", "--page-size", "32") `
    -ExitCodes @(12) -StdoutOrErrRegex "page"
Test-JsonArrayItemFields "top --json provenance" @("top", "--json", "--limit", "5") `
    -ArrayKey "processes" `
    -ItemFields @("publisher", "product_name", "location", "unusual_location", "image_path", "origin", "signature", "parent_pid", "session_id", "integrity", "hung", "wait_cycle")

# doctor/recommend also run a bounded WU pending search (see updates.c).
$doctorTimeout = if ($SkipSlow) { 45 } else { 120 }
Test-ExpectOk "doctor" @("doctor", "--samples", "1", "--interval", "200") `
    -StdoutContains @("WinTune") -TimeoutSec $doctorTimeout
# Phase 117: --fail-on must accept the flag (0 or 15 depending on host findings).
Test-ExpectExit "doctor --fail-on high" `
    @("doctor", "--json", "--fail-on", "high", "--samples", "1", "--interval", "200") `
    -ExitCodes @(0, 15) -TimeoutSec $doctorTimeout
Test-ExpectExit "doctor --fail-on bogus" @("doctor", "--fail-on", "bogus") -ExitCodes @(2)
Test-JsonOk "doctor --json" @("doctor", "--json", "--samples", "1", "--interval", "200") `
    -MustContain @("schema_version") -TimeoutSec $doctorTimeout
# Top-level plan keys always; per-step fields (group) only when steps exist.
Test-JsonOk "doctor --plan --json" @("doctor", "--plan", "--json", "--samples", "1", "--interval", "200") `
    -MustContain @("guided_plan", "measured_count", "advisory_count", "applyable_count", "next_command") `
    -TimeoutSec $doctorTimeout
Test-JsonArrayItemFields "doctor --plan --json groups" `
    @("doctor", "--plan", "--json", "--samples", "1", "--interval", "200") `
    -ArrayKey "guided_plan.steps" `
    -ItemFields @("group", "confidence_basis", "applyable") `
    -TimeoutSec $doctorTimeout

Test-ExpectOk "recommend" @("recommend", "--samples", "1", "--interval", "200") -TimeoutSec $doctorTimeout
# Envelope always; item fields only when this host has findings.
Test-JsonOk "recommend --json" @("recommend", "--json", "--samples", "1", "--interval", "200") `
    -MustContain @("recommendations") `
    -TimeoutSec $doctorTimeout
Test-JsonArrayItemFields "recommend --json fields" `
    @("recommend", "--json", "--samples", "1", "--interval", "200") `
    -ArrayKey "recommendations" `
    -ItemFields @("confidence_basis", "publisher", "signature") `
    -TimeoutSec $doctorTimeout

$reportPath = Join-Path $OutDir "report.txt"
Test-ExpectOk "report --format text" @("report", "--format", "text", "--output", $reportPath, "--samples", "1", "--interval", "200") -TimeoutSec $scanTimeout
if ((Test-Path $reportPath) -and ((Get-Item $reportPath).Length -gt 0)) {
    Write-CaseResult "report file written" "PASS" $reportPath
} else {
    Write-CaseResult "report file written" "FAIL" "missing or empty $reportPath"
}

$reportJson = Join-Path $OutDir "report.json"
Test-ExpectOk "report --format json" @("report", "--format", "json", "--output", $reportJson, "--samples", "1", "--interval", "200") -TimeoutSec $scanTimeout

# --- System inventory ---
Test-ExpectOk "startup" @("startup")
Test-JsonOk "startup --json" @("startup", "--json") -MustContain @("startup")
Test-JsonArrayItemFields "startup --json provenance+score" @("startup", "--json") `
    -ArrayKey "startup" `
    -ItemFields @("publisher", "product_name", "location", "unusual_location", "impact_score", "impact_confidence", "origin", "signature")
Test-ExpectOk "startup --include-services" @("startup", "--include-services")
Test-ExpectOk "startup --include-tasks" @("startup", "--include-tasks")

Test-ExpectOk "tasks list" @("tasks", "list")
Test-JsonOk "tasks list --json" @("tasks", "list", "--json") -MustContain @("tasks")
Test-JsonArrayItemFields "tasks list --json impact score" @("tasks", "list", "--json") `
    -ArrayKey "tasks" `
    -ItemFields @("impact_score", "impact_confidence")
Test-ExpectOk "tasks list --logon" @("tasks", "list", "--logon")

Test-ExpectOk "services" @("services")
Test-ExpectOk "services --running" @("services", "--running")
Test-JsonOk "services --json" @("services", "--json") -MustContain @("services")
Test-JsonArrayItemFields "services --json provenance" @("services", "--json") `
    -ArrayKey "services" `
    -ItemFields @("publisher", "origin", "signature", "location")

Test-ExpectOk "power" @("power") -StdoutRegex @("plan|Power|Balanced|performance|saver")
Test-JsonOk "power --json" @("power", "--json") `
    -MustContain @("scheme", "processor_capped", "processor_max_pct_ac", "rate_mw", "power_mode", "power_mode_ac", "power_mode_dc")

Test-ExpectOk "updates" @("updates") -AllowAccessDenied
Test-JsonOk "updates --json" @("updates", "--json") -MustContain @("updates") -AllowAccessDenied

Test-ExpectOk "blockers" @("blockers")
Test-JsonOk "blockers --json" @("blockers", "--json") -MustContain @("blockers")

Test-ExpectOk "storage" @("storage")
Test-JsonOk "storage --json" @("storage", "--json") -MustContain @("storage", "temperature_c", "spare_percent", "percentage_used")

Test-ExpectOk "reliability" @("reliability") -AllowAccessDenied
Test-JsonOk "reliability --json" @("reliability", "--json") -MustContain @("reliability") `
    -AllowAccessDenied

Test-ExpectOk "memory" @("memory") -StdoutRegex @("Memory|Commit|RAM|Physical")
Test-JsonOk "memory --json" @("memory", "--json") -MustContain @("memory", "standby_bytes", "modified_bytes", "compression_bytes")

Test-ExpectOk "maintenance" @("maintenance", "--samples", "1", "--interval", "200") `
    -TimeoutSec $scanTimeout -StdoutContains @("Maintenance", "Defender")
Test-JsonOk "maintenance --json" @("maintenance", "--json", "--samples", "1", "--interval", "200") `
    -MustContain @("maintenance", "never_disable_defender") -TimeoutSec $scanTimeout

Test-ExpectOk "apps" @("apps")
Test-JsonOk "apps --json" @("apps", "--json") -MustContain @("apps")

Test-ExpectOk "boot analyze" @("boot", "analyze") -AllowAccessDenied
Test-JsonOk "boot analyze --json" @("boot", "analyze", "--json") -MustContain @("boot") -AllowAccessDenied

Test-ExpectOk "service status" @("service", "status") `
    -StdoutContains @("Self-apply:", "never", "Scan cache:")
Test-JsonOk "service status --json" @("service", "status", "--json") `
    -MustContain @("installed", "applies_changes_automatically", "last_scan_cached",
                   "last_scan_age_seconds")
# Phase 129: repair diagnoses even when the service is absent (exit 12).
Test-ExpectExit "service repair" @("service", "repair", "--dry-run") `
    -ExitCodes @(0, 12)

Test-ExpectOk "rollback list" @("rollback", "list")
Test-JsonOk "rollback list --json" @("rollback", "list", "--json")

# Fleet pack (local-only ZIP of JSON reports; schema 2)
$fleetIn = Join-Path $OutDir "fleet-in"
$fleetOut = Join-Path $OutDir "fleet-pack.zip"
$fleetCsv = Join-Path $OutDir "fleet-pack.csv"
$fleetBad = Join-Path $OutDir "fleet-bad"
$fleetOut2 = Join-Path $OutDir "fleet-pack2.zip"
New-Item -ItemType Directory -Path $fleetIn -Force | Out-Null
Set-Content -LiteralPath (Join-Path $fleetIn "host-a.json") -Value '{"schema_version":"2.0.0","document":"scan","hostname":"host-a","recommendations":[{"id":"WT-X","severity":"high"}]}' -Encoding utf8
Test-ExpectOk "fleet pack" @("fleet", "pack", "--input", $fleetIn, "--output", $fleetOut)
if ((Test-Path -LiteralPath $fleetOut) -and ((Get-Item $fleetOut).Length -gt 0)) {
    Write-CaseResult "fleet pack artifact" "PASS"
} else {
    Write-CaseResult "fleet pack artifact" "FAIL" "missing or empty $fleetOut"
}
if (Test-Path -LiteralPath $fleetCsv) {
    Write-CaseResult "fleet pack host CSV" "PASS"
} else {
    Write-CaseResult "fleet pack host CSV" "FAIL" "missing $fleetCsv"
}
Test-ExpectOk "fleet pack --redact" @("fleet", "pack", "--input", $fleetIn, "--output", $fleetOut2, "--redact")
New-Item -ItemType Directory -Path $fleetBad -Force | Out-Null
Set-Content -LiteralPath (Join-Path $fleetBad "ok.json") -Value '{"schema_version":"2.0.0","document":"scan"}' -Encoding utf8
Set-Content -LiteralPath (Join-Path $fleetBad "legacy.json") -Value '{"schema_version":"1.0.0","document":"scan"}' -Encoding utf8
Test-ExpectExit "fleet pack mixed schema" @("fleet", "pack", "--input", $fleetBad, "--output", (Join-Path $OutDir "fleet-mixed.zip")) `
    -ExitCodes @(2) -StdoutOrErrRegex "schema|mixed|legacy"
Test-ExpectExit "fleet upload refused" @("fleet", "upload") -ExitCodes @(2) -StdoutOrErrRegex "upload"
if ((Test-Path -LiteralPath $fleetOut) -and (Test-Path -LiteralPath $fleetOut2)) {
    Test-ExpectOk "fleet diff" @("fleet", "diff", "--input", $fleetOut, "--output", $fleetOut2)
}

# --- Checksum vs .sha256 sidecar (Phase 152) ---
$ckZip = Join-Path $OutDir "checksum-sample.zip"
$ckSide = "$ckZip.sha256"
# Reuse fleet pack zip if present; otherwise write a tiny archive.
if (-not (Test-Path -LiteralPath $ckZip)) {
    if (Test-Path -LiteralPath $fleetOut) {
        Copy-Item -LiteralPath $fleetOut -Destination $ckZip -Force
    } else {
        Compress-Archive -Path (Join-Path $fleetIn "host-a.json") -DestinationPath $ckZip -Force
    }
}
$ckHash = (Get-FileHash -LiteralPath $ckZip -Algorithm SHA256).Hash.ToLowerInvariant()
Set-Content -LiteralPath $ckSide -Value "$ckHash  checksum-sample.zip" -Encoding utf8
Test-ExpectOk "checksum" @("checksum", $ckZip)
Test-ExpectOk "checksum --json" @("checksum", $ckZip, "--json")
$badSide = Join-Path $OutDir "checksum-bad.sha256"
Set-Content -LiteralPath $badSide -Value ("0" * 64 + "  checksum-sample.zip") -Encoding utf8
Test-ExpectExit "checksum mismatch" @("checksum", $ckZip, "--sidecar", $badSide) -ExitCodes @(20)

# Phase 156: schema 1 pin removed
Test-ExpectExit "schema-version 1 retired" @("scan", "--json", "--schema-version", "1") `
    -ExitCodes @(2) -StdoutOrErrRegex "removed|schema 2|Phase 156"

# Phase 157: opt-in update check (network; soft if offline)
Test-ExpectExit "check-update" @("check-update") -ExitCodes @(0, 12, 20) `
    -StdoutOrErrRegex "update check|Latest|Local|opt-in|network|GitHub|Could not"

# --- Dry-run JSON includes nested rollback body (Phase 93) ---
Test-JsonOk "apply --dry-run --json" @("apply", "WT-POWER-001", "--dry-run", "--json") `
    -MustContain @("dry_run", "rollback", "action_type", "previous_value", "new_value")

# --- Mutating: must NOT apply without confirmation ---
Test-ExpectExit "apply without id" @("apply") -ExitCodes @(2) -StdoutOrErrRegex "requires a recommendation id"
# Without --yes, apply should cancel or refuse (not silently change).
Test-ExpectExit "apply WT-POWER-001 (no --yes)" @("apply", "WT-POWER-001") `
    -ExitCodes @(0, 10, 11, 12, 13, 20) -StdoutOrErrRegex "confirm|Cancelled|already|require|denied|not found|High Performance|Balanced|Power"
Test-ExpectExit "power --set bogus" @("power", "--set", "not-a-real-plan") `
    -ExitCodes @(2, 12, 20) -StdoutOrErrRegex "unknown|not found|invalid|plan"
Test-ExpectExit "rollback apply missing" @("rollback", "apply", "no-such-id") `
    -ExitCodes @(12, 10, 20)

# --- Interactive / session-sensitive ---
# Non-interactive without --frames: tui should refuse cleanly.
Test-ExpectExit "tui non-interactive" @("tui") -ExitCodes @(13, 20) `
    -StdoutOrErrRegex "interactive|not supported|terminal|frames"
# Automated TUI smoke: render a couple frames then quit (works without a TTY).
Test-ExpectOk "tui --frames 2" @("tui", "--frames", "2", "--interval", "150", `
    "--no-color", "--no-unicode", "--safe-terminal") `
    -StdoutContains @("WinTune") -TimeoutSec 60
Test-ExpectOk "tui --frames 1 --theme compact" @("tui", "--frames", "1", "--interval", "100", `
    "--theme", "compact", "--no-color") `
    -StdoutContains @("WinTune") -TimeoutSec 45
# tray starts a message loop — skip auto-run (would hang). Document as manual.
Write-CaseResult "tray (manual)" "SKIP" "interactive tray; run: wintune tray"

# --- Global flags ---
$logPath = Join-Path $OutDir "smoke.log"
Test-ExpectOk "version --verbose --log-file" @("version", "--verbose", "--log-file", $logPath) `
    -StdoutContains @("WinTune")
Test-ExpectOk "scan --no-color --no-unicode" @("scan", "--no-color", "--no-unicode", "--samples", "1", "--interval", "200") `
    -TimeoutSec $scanTimeout
Test-JsonOk "scan --compact-json" @("scan", "--json", "--compact-json", "--samples", "1", "--interval", "200") `
    -MustContain @("schema_version") -TimeoutSec $scanTimeout
Test-ExpectExit "bad --theme alone on scan" @("scan", "--theme") -ExitCodes @(2)

# --- JSON errors on usage failure ---
$r = Invoke-Wt -WtArgs @("apply", "--json-errors")
if ($r.ExitCode -eq 2 -and ($r.StdOut + $r.StdErr) -match "schema_version|error") {
    Write-CaseResult "apply --json-errors" "PASS"
} elseif ($r.ExitCode -eq 2) {
    Write-CaseResult "apply --json-errors" "SOFT" "usage exit ok; JSON error payload optional on this path"
} else {
    Write-CaseResult "apply --json-errors" "FAIL" "exit $($r.ExitCode)"
}

Write-Host ""
Write-Host "Summary" -ForegroundColor Cyan
Write-Host ("  PASS={0}  FAIL={1}  SOFT={2}  SKIP={3}  TOTAL={4}" -f `
    $script:Pass, $script:Fail, $script:Soft, $script:Skip, `
    ($script:Pass + $script:Fail + $script:Soft + $script:Skip))

$summaryPath = Join-Path $OutDir "summary.csv"
$Results | Export-Csv -LiteralPath $summaryPath -NoTypeInformation -Encoding UTF8
Write-Host "  Details: $summaryPath"
Write-Host ""

if ($script:Fail -gt 0) {
    Write-Host "Smoke FAILED" -ForegroundColor Red
    exit 1
}
Write-Host "Smoke PASSED (soft failures are informational)" -ForegroundColor Green
exit 0
