# Phase 149–150: fill packaging/winget YAML hashes from release zips.
# Also fails if the portable exe imports VCRUNTIME140.dll (static CRT gate).
#
# Usage:
#   .\scripts\update-winget-hashes.ps1 -Version 0.4.0
#   .\scripts\update-winget-hashes.ps1 -Version 0.4.0 -DistDir dist -SkipArm64

param(
    [Parameter(Mandatory = $true)]
    [string]$Version,
    [string]$DistDir = "dist",
    [string]$ManifestDir = "packaging\winget",
    [string]$GitHubOwnerRepo = "Skpow1234/TheWindowsTunning",
    [switch]$SkipArm64,
    [switch]$SkipCrtCheck
)

$ErrorActionPreference = "Stop"
$Version = $Version.TrimStart("v", "V")

$Root = Split-Path -Parent (Split-Path -Parent $MyInvocation.MyCommand.Path)
Set-Location $Root

$VerifyScript = Join-Path $Root "scripts\verify-portable-exe.ps1"
$InstallerYaml = Join-Path $Root (Join-Path $ManifestDir "WinTune.WinTune.installer.yaml")
$VersionYaml = Join-Path $Root (Join-Path $ManifestDir "WinTune.WinTune.yaml")
$LocaleYaml = Join-Path $Root (Join-Path $ManifestDir "WinTune.WinTune.locale.en-US.yaml")

foreach ($p in @($InstallerYaml, $VersionYaml, $LocaleYaml, $VerifyScript)) {
    if (-not (Test-Path -LiteralPath $p)) {
        Write-Error "Missing required file: $p"
        exit 1
    }
}

function Get-ZipSha256 {
    param([string]$ZipPath)
    $sidecar = "$ZipPath.sha256"
    if (Test-Path -LiteralPath $sidecar) {
        $line = (Get-Content -LiteralPath $sidecar -Raw).Trim()
        if ($line -match "^([0-9a-fA-F]{64})\b") {
            return $Matches[1].ToLowerInvariant()
        }
    }
    return (Get-FileHash -LiteralPath $ZipPath -Algorithm SHA256).Hash.ToLowerInvariant()
}

function Test-StaticCrt {
    param([string]$ZipPath, [string]$Arch)
    if ($SkipCrtCheck) {
        Write-Host "Skipping CRT gate for $Arch (-SkipCrtCheck)"
        return
    }
    $tmp = Join-Path ([System.IO.Path]::GetTempPath()) ("wintune-winget-" + [guid]::NewGuid().ToString("n"))
    New-Item -ItemType Directory -Path $tmp -Force | Out-Null
    try {
        Expand-Archive -LiteralPath $ZipPath -DestinationPath $tmp -Force
        $exe = Get-ChildItem -LiteralPath $tmp -Recurse -Filter "wintune.exe" |
            Select-Object -First 1
        if ($null -eq $exe) {
            Write-Error "wintune.exe not found inside $ZipPath"
            exit 1
        }
        Write-Host "CRT gate ($Arch): $($exe.FullName)"
        & $VerifyScript -Path $exe.FullName
        if ($LASTEXITCODE -ne 0) {
            Write-Error "Static CRT gate failed for $Arch (VCRUNTIME140.dll or other dynamic VC++ runtime)."
            exit 1
        }
    } finally {
        Remove-Item -LiteralPath $tmp -Recurse -Force -ErrorAction SilentlyContinue
    }
}

$arches = @("x64")
if (-not $SkipArm64) {
    $arches += "arm64"
}

$hashes = @{}
$urls = @{}
foreach ($arch in $arches) {
    $name = "WinTune-$Version-win-$arch.zip"
    $zip = Join-Path $DistDir $name
    if (-not (Test-Path -LiteralPath $zip)) {
        if ($arch -eq "arm64") {
            Write-Warning "ARM64 zip missing ($zip); leaving arm64 InstallerSha256 unchanged."
            continue
        }
        Write-Error "Release zip not found: $zip"
        exit 1
    }
    Test-StaticCrt -ZipPath $zip -Arch $arch
    $hashes[$arch] = Get-ZipSha256 -ZipPath $zip
    $urls[$arch] = "https://github.com/$GitHubOwnerRepo/releases/download/v$Version/$name"
    Write-Host "$arch SHA-256: $($hashes[$arch])"
}

# Windows PowerShell 5.x "utf8" is UTF-8 *with BOM* and Get-Content defaults to
# the system ANSI code page — that turns an em dash into "â€"" and prepends BOM.
$Utf8NoBom = New-Object System.Text.UTF8Encoding $false

function Read-Utf8Text {
    param([string]$Path)
    return [System.IO.File]::ReadAllText($Path, $Utf8NoBom)
}

function Write-Utf8NoBom {
    param(
        [string]$Path,
        [string]$Text
    )
    if (-not $Text.EndsWith("`n")) {
        $Text += "`n"
    }
    [System.IO.File]::WriteAllText($Path, $Text, $Utf8NoBom)
}

function Set-YamlField {
    param(
        [string]$Path,
        [string]$Key,
        [string]$Value
    )
    $text = Read-Utf8Text -Path $Path
    $pattern = "(?m)^($Key):\s*.*$"
    if ($text -notmatch $pattern) {
        Write-Error "Field '$Key' not found in $Path"
        exit 1
    }
    $text = [regex]::Replace($text, $pattern, "`$1: $Value")
    Write-Utf8NoBom -Path $Path -Text $text
}

function Set-InstallerSha {
    param(
        [string]$Path,
        [string]$Arch,
        [string]$Sha,
        [string]$Url
    )
    $lines = (Read-Utf8Text -Path $Path) -split "`r?`n", -1
    if ($lines.Count -gt 0 -and $lines[-1] -eq "") {
        $lines = $lines[0..($lines.Count - 2)]
    }
    $out = New-Object System.Collections.Generic.List[string]
    $inArch = $false
    foreach ($line in $lines) {
        if ($line -match "^\s+-\s+Architecture:\s+$Arch\s*$") {
            $inArch = $true
            $out.Add($line) | Out-Null
            continue
        }
        if ($inArch -and $line -match "^\s+-\s+Architecture:\s+") {
            $inArch = $false
        }
        if ($inArch -and $line -match "^(\s+InstallerUrl:)\s*.*$") {
            $out.Add("$($Matches[1]) $Url") | Out-Null
            continue
        }
        if ($inArch -and $line -match "^(\s+InstallerSha256:)\s*.*$") {
            $out.Add("$($Matches[1]) $Sha") | Out-Null
            $inArch = $false
            continue
        }
        $out.Add($line) | Out-Null
    }
    Write-Utf8NoBom -Path $Path -Text ($out -join "`n")
}

$today = (Get-Date).ToString("yyyy-MM-dd")

foreach ($yaml in @($InstallerYaml, $VersionYaml, $LocaleYaml)) {
    Set-YamlField -Path $yaml -Key "PackageVersion" -Value $Version
}
Set-YamlField -Path $InstallerYaml -Key "ReleaseDate" -Value $today
Set-YamlField -Path $LocaleYaml -Key "ReleaseNotesUrl" -Value "https://github.com/$GitHubOwnerRepo/releases/tag/v$Version"

foreach ($arch in $hashes.Keys) {
    Set-InstallerSha -Path $InstallerYaml -Arch $arch -Sha $hashes[$arch] -Url $urls[$arch]
}

Write-Host ""
Write-Host "Updated winget manifests for $Version"
Write-Host "  $InstallerYaml"
Write-Host "  $VersionYaml"
Write-Host "  $LocaleYaml"
Write-Host "Next: winget validate .\packaging\winget\  (Phase 155 submits to winget-pkgs)"
exit 0
