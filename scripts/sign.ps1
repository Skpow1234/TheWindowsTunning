# Authenticode sign and/or verify WinTune binaries (Phases 52 / 154).
#
# Never commits certificates. Signing runs only when credentials are present
# (Trusted Signing OIDC env, or -Sign with an explicit PFX path).
#
# Usage:
#   .\scripts\sign.ps1 -Path .\dist\...\wintune.exe -Verify -AllowUnsigned
#   .\scripts\sign.ps1 -Path .\dist\...\wintune.exe -SignIfConfigured
#   .\scripts\sign.ps1 -Path .\wintune.exe -Sign -PfxPath cert.pfx
#
# Env (optional, for CI):
#   WINTUNE_TRUSTED_SIGNING  — "true" to prefer Azure Trusted Signing (OIDC)
#   WINTUNE_TS_ENDPOINT      — regional codesigning endpoint (repo var)
#   WINTUNE_TS_ACCOUNT       — Trusted Signing account name (repo var)
#   WINTUNE_TS_PROFILE       — certificate profile name (repo var)
#   WINTUNE_TS_DLIB          — optional path to Azure.CodeSigning.Dlib.dll
#   WINTUNE_SIGN_PFX_BASE64  — base64-encoded .pfx (fallback)
#   WINTUNE_SIGN_PASSWORD    — PFX password
#   WINTUNE_SIGN_TIMESTAMP   — timestamp URL (default DigiCert / ACS)
#   WINTUNE_SIGN_ENABLED     — "true" to require SignIfConfigured to sign

param(
    [Parameter(Mandatory = $true)]
    [string]$Path,

    [switch]$Sign,
    [switch]$SignIfConfigured,
    [switch]$Verify,
    [switch]$AllowUnsigned,
    [switch]$RequireSigned,

    [string]$PfxPath = "",
    [string]$Password = "",
    [string]$TimestampUrl = "",
    [string]$Description = "WinTune",
    [switch]$WriteSigningStatus
)

$ErrorActionPreference = "Stop"

function Find-SignTool {
    $cmd = Get-Command signtool.exe -ErrorAction SilentlyContinue
    if ($null -ne $cmd) { return $cmd.Source }

    $kitsRoot = "${env:ProgramFiles(x86)}\Windows Kits\10\bin"
    if (Test-Path -LiteralPath $kitsRoot) {
        $candidates = Get-ChildItem -LiteralPath $kitsRoot -Filter "signtool.exe" -Recurse `
            -ErrorAction SilentlyContinue |
            Where-Object { $_.FullName -match '\\x64\\signtool\.exe$' } |
            Sort-Object FullName -Descending
        if ($candidates.Count -gt 0) { return $candidates[0].FullName }
    }
    return $null
}

function Test-IsAuthenticodeSigned {
    param([string]$FilePath)
    try {
        $sig = Get-AuthenticodeSignature -FilePath $FilePath
        return ($sig.Status -eq "Valid")
    } catch {
        return $false
    }
}

function Write-SigningStatusFile {
    param(
        [string]$ExePath,
        [string]$Status
    )
    if (-not $WriteSigningStatus) { return }
    $dir = Split-Path -Parent $ExePath
    if ([string]::IsNullOrWhiteSpace($dir)) { return }
    $out = Join-Path $dir "SIGNING.txt"
    Set-Content -LiteralPath $out -Value $Status -NoNewline -Encoding utf8
}

if (-not (Test-Path -LiteralPath $Path)) {
    Write-Error "File not found: $Path"
    exit 1
}

$Path = (Resolve-Path -LiteralPath $Path).Path
$SignTool = Find-SignTool

if ([string]::IsNullOrWhiteSpace($TimestampUrl)) {
    if (-not [string]::IsNullOrWhiteSpace($env:WINTUNE_SIGN_TIMESTAMP)) {
        $TimestampUrl = $env:WINTUNE_SIGN_TIMESTAMP
    } else {
        $TimestampUrl = "http://timestamp.digicert.com"
    }
}

function Test-TrustedSigningConfigured {
    $on = ($env:WINTUNE_TRUSTED_SIGNING -eq "true" -or
           $env:WINTUNE_TRUSTED_SIGNING -eq "1")
    if (-not $on) { return $false }
    return (-not [string]::IsNullOrWhiteSpace($env:WINTUNE_TS_ENDPOINT) -and
            -not [string]::IsNullOrWhiteSpace($env:WINTUNE_TS_ACCOUNT) -and
            -not [string]::IsNullOrWhiteSpace($env:WINTUNE_TS_PROFILE))
}

function Get-TrustedSigningDlib {
    if (-not [string]::IsNullOrWhiteSpace($env:WINTUNE_TS_DLIB) -and
        (Test-Path -LiteralPath $env:WINTUNE_TS_DLIB)) {
        return (Resolve-Path -LiteralPath $env:WINTUNE_TS_DLIB).Path
    }
    $roots = @(
        "${env:ProgramFiles(x86)}\Windows Kits\10\bin",
        "$env:USERPROFILE\.nuget\packages\microsoft.trusted.signing.client",
        "$env:ProgramFiles\Microsoft Trusted Signing Client"
    )
    foreach ($root in $roots) {
        if (-not (Test-Path -LiteralPath $root)) { continue }
        $hit = Get-ChildItem -LiteralPath $root -Filter "Azure.CodeSigning.Dlib.dll" -Recurse `
            -ErrorAction SilentlyContinue | Select-Object -First 1
        if ($null -ne $hit) { return $hit.FullName }
    }
    # Best-effort NuGet restore into TEMP (no secrets; public package).
    $pkgDir = Join-Path $env:TEMP "wintune-ts-client"
    $nupkg = Join-Path $pkgDir "Microsoft.Trusted.Signing.Client.nupkg"
    New-Item -ItemType Directory -Path $pkgDir -Force | Out-Null
    $url = "https://api.nuget.org/v3-flatcontainer/microsoft.trusted.signing.client/1.0.60/microsoft.trusted.signing.client.1.0.60.nupkg"
    try {
        Invoke-WebRequest -Uri $url -OutFile $nupkg -UseBasicParsing
        Expand-Archive -LiteralPath $nupkg -DestinationPath $pkgDir -Force -ErrorAction SilentlyContinue
        # nupkg is zip; Expand-Archive works after rename on some hosts
        if (-not (Test-Path -LiteralPath (Join-Path $pkgDir "bin"))) {
            Copy-Item $nupkg ($nupkg + ".zip") -Force
            Expand-Archive -LiteralPath ($nupkg + ".zip") -DestinationPath $pkgDir -Force
        }
        $hit = Get-ChildItem -LiteralPath $pkgDir -Filter "Azure.CodeSigning.Dlib.dll" -Recurse `
            -ErrorAction SilentlyContinue | Select-Object -First 1
        if ($null -ne $hit) { return $hit.FullName }
    } catch {
        Write-Host "Trusted Signing dlib download failed: $($_.Exception.Message)"
    }
    return $null
}

function Invoke-TrustedSigning {
    param([string]$FilePath, [string]$SignToolPath)

    $dlib = Get-TrustedSigningDlib
    if ($null -eq $dlib) {
        throw "Azure.CodeSigning.Dlib.dll not found. Set WINTUNE_TS_DLIB or install Microsoft.Trusted.Signing.Client."
    }
    $meta = Join-Path $env:TEMP ("wintune-ts-" + [guid]::NewGuid().ToString("n") + ".json")
    $payload = @{
        Endpoint               = $env:WINTUNE_TS_ENDPOINT.TrimEnd("/")
        CodeSigningAccountName = $env:WINTUNE_TS_ACCOUNT
        CertificateProfileName = $env:WINTUNE_TS_PROFILE
    } | ConvertTo-Json -Compress
    Set-Content -LiteralPath $meta -Value $payload -Encoding utf8
    $tsUrl = $TimestampUrl
    if ($tsUrl -eq "http://timestamp.digicert.com") {
        $tsUrl = "http://timestamp.acs.microsoft.com"
    }
    Write-Host "Trusted Signing $FilePath (account from env; tenant names not hardcoded) ..."
    $signArgs = @(
        "sign", "/v", "/fd", "SHA256", "/td", "SHA256",
        "/tr", $tsUrl,
        "/dlib", $dlib,
        "/dmdf", $meta,
        "/d", $Description,
        $FilePath
    )
    try {
        & $SignToolPath @signArgs
        if ($LASTEXITCODE -ne 0) {
            throw "signtool Trusted Signing failed (exit $LASTEXITCODE)"
        }
    } finally {
        Remove-Item -LiteralPath $meta -Force -ErrorAction SilentlyContinue
    }
}

$useTrusted = Test-TrustedSigningConfigured
$doSign = $false
if ($Sign) {
    $doSign = $true
} elseif ($SignIfConfigured) {
    $enabled = ($env:WINTUNE_SIGN_ENABLED -eq "true" -or
                $env:WINTUNE_SIGN_ENABLED -eq "1")
    $hasPfxEnv = -not [string]::IsNullOrWhiteSpace($env:WINTUNE_SIGN_PFX_BASE64)
    $hasPfxPath = -not [string]::IsNullOrWhiteSpace($PfxPath) -and (Test-Path -LiteralPath $PfxPath)
    if ($useTrusted -or $enabled -or $hasPfxEnv -or $hasPfxPath) {
        $doSign = $true
    } else {
        Write-Host "Signing skipped (no Trusted Signing / WINTUNE_SIGN_* / -PfxPath)."
        Write-SigningStatusFile -ExePath $Path -Status "unsigned"
    }
}

if ($doSign) {
    if ($null -eq $SignTool) {
        Write-Error "signtool.exe not found. Install Windows SDK Signing Tools."
        exit 1
    }

    $tempPfx = $null
    try {
        if ($useTrusted) {
            Invoke-TrustedSigning -FilePath $Path -SignToolPath $SignTool
        } else {
            if ([string]::IsNullOrWhiteSpace($PfxPath)) {
                if ([string]::IsNullOrWhiteSpace($env:WINTUNE_SIGN_PFX_BASE64)) {
                    Write-Error "Signing requested but no Trusted Signing config, -PfxPath, or WINTUNE_SIGN_PFX_BASE64."
                    exit 1
                }
                $bytes = [Convert]::FromBase64String($env:WINTUNE_SIGN_PFX_BASE64)
                $tempPfx = Join-Path $env:TEMP ("wintune-sign-" + [guid]::NewGuid().ToString("n") + ".pfx")
                [IO.File]::WriteAllBytes($tempPfx, $bytes)
                $PfxPath = $tempPfx
            }

            if ([string]::IsNullOrWhiteSpace($Password)) {
                $Password = $env:WINTUNE_SIGN_PASSWORD
            }
            if ($null -eq $Password) { $Password = "" }

            Write-Host "Signing $Path (PFX fallback) ..."
            $signArgs = @(
                "sign",
                "/fd", "SHA256",
                "/td", "SHA256",
                "/tr", $TimestampUrl,
                "/f", $PfxPath,
                "/d", $Description
            )
            if (-not [string]::IsNullOrWhiteSpace($Password)) {
                $signArgs += @("/p", $Password)
            }
            $signArgs += $Path

            & $SignTool @signArgs
            if ($LASTEXITCODE -ne 0) {
                throw "signtool sign failed (exit $LASTEXITCODE)"
            }
        }

        Write-SigningStatusFile -ExePath $Path -Status "signed"
        Write-Host "Signed OK."
        $Verify = $true
        $RequireSigned = $true
        $AllowUnsigned = $false
    } finally {
        if ($null -ne $tempPfx -and (Test-Path -LiteralPath $tempPfx)) {
            Remove-Item -LiteralPath $tempPfx -Force -ErrorAction SilentlyContinue
        }
    }
}

if ($Verify -or $RequireSigned) {
    $valid = Test-IsAuthenticodeSigned -FilePath $Path
    if ($valid) {
        Write-Host "Authenticode verify OK: $Path"
        if ($null -ne $SignTool) {
            & $SignTool verify /pa $Path
            if ($LASTEXITCODE -ne 0) {
                Write-Error "signtool verify failed (exit $LASTEXITCODE)"
                exit 1
            }
        }
        if (-not $doSign) {
            Write-SigningStatusFile -ExePath $Path -Status "signed"
        }
        exit 0
    }

    if ($RequireSigned) {
        Write-Error "Authenticode signature required but missing/invalid: $Path"
        exit 1
    }
    if ($AllowUnsigned) {
        Write-Host "Authenticode not present (allowed): $Path"
        Write-SigningStatusFile -ExePath $Path -Status "unsigned"
        exit 0
    }

    Write-Error "Authenticode signature missing/invalid: $Path (pass -AllowUnsigned to soft-pass)"
    exit 1
}

exit 0
