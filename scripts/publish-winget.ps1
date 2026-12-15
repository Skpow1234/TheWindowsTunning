# Phase 155: submit packaging/winget manifests to microsoft/winget-pkgs.
# Does NOT run on pull requests. Intended after a stable GitHub Release
# (Phase 149 fills hashes first via update-winget-hashes.ps1).
#
# Usage:
#   .\scripts\publish-winget.ps1 -Version 0.4.0
#   .\scripts\publish-winget.ps1 -Version 0.4.0 -DryRun
#
# Requires: gh authenticated with permission to fork/PR winget-pkgs.
# Token: GH_TOKEN / GITHUB_TOKEN (never commit tokens).

param(
    [Parameter(Mandatory = $true)]
    [string]$Version,
    [string]$ManifestDir = "packaging\winget",
    [string]$WingetPkgs = "microsoft/winget-pkgs",
    [string]$PackageId = "WinTune.WinTune",
    [switch]$DryRun
)

$ErrorActionPreference = "Stop"
$Version = $Version.TrimStart("v", "V")

$Root = Split-Path -Parent (Split-Path -Parent $MyInvocation.MyCommand.Path)
Set-Location $Root

$src = Join-Path $Root $ManifestDir
foreach ($f in @(
        "WinTune.WinTune.yaml",
        "WinTune.WinTune.installer.yaml",
        "WinTune.WinTune.locale.en-US.yaml")) {
    $p = Join-Path $src $f
    if (-not (Test-Path -LiteralPath $p)) {
        Write-Error "Missing manifest: $p"
        exit 1
    }
}

$gh = Get-Command gh -ErrorAction SilentlyContinue
if ($null -eq $gh) {
    Write-Error "GitHub CLI (gh) is required to open the winget-pkgs PR."
    exit 1
}

# PackageIdentifier WinTune.WinTune → manifests/w/WinTune/WinTune/<ver>/
$destRel = "manifests/w/WinTune/WinTune/$Version"
Write-Host "Submitting $PackageId $Version to $WingetPkgs ($destRel)"

if ($DryRun) {
    Write-Host "[DryRun] Would copy manifests from $src into a fork PR at $destRel"
    Get-ChildItem -LiteralPath $src -Filter "*.yaml" | ForEach-Object {
        Write-Host "  $($_.Name)"
    }
    exit 0
}

$work = Join-Path $env:TEMP ("wintune-winget-" + [guid]::NewGuid().ToString("n"))
New-Item -ItemType Directory -Path $work -Force | Out-Null
try {
    Push-Location $work
    & gh repo clone $WingetPkgs winget-pkgs -- --depth 1
    if ($LASTEXITCODE -ne 0) { throw "gh repo clone failed" }
    Set-Location winget-pkgs

    $branch = "WinTune.WinTune-$Version"
    & gh repo fork --remote=true --clone=false 2>$null
    & git checkout -b $branch
    $dest = Join-Path (Get-Location) $destRel
    New-Item -ItemType Directory -Path $dest -Force | Out-Null
    Copy-Item -Path (Join-Path $src "*.yaml") -Destination $dest -Force

    & git add -- $destRel
    & git -c user.name="WinTune Release" -c user.email="wintune-release@users.noreply.github.com" `
        commit -m "New version: WinTune.WinTune version $Version"
    & git push -u origin $branch
    if ($LASTEXITCODE -ne 0) { throw "git push failed" }

    & gh pr create --repo $WingetPkgs `
        --title "New version: WinTune.WinTune version $Version" `
        --body "Automated submission of WinTune.WinTune $Version from the WinTune release workflow (Phase 155). Hashes filled by update-winget-hashes.ps1."
    if ($LASTEXITCODE -ne 0) { throw "gh pr create failed" }
    Write-Host "winget-pkgs PR opened for $Version"
} finally {
    Pop-Location -ErrorAction SilentlyContinue
    Remove-Item -LiteralPath $work -Recurse -Force -ErrorAction SilentlyContinue
}
exit 0
