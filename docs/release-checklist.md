# Release checklist

Use this before tagging a GitHub Release.

## Pre-flight

- [ ] `main` builds clean locally: `.\scripts\build.ps1 -Config Release`
- [ ] Unit tests: `.\scripts\test.ps1 -Config Release`
- [ ] CLI smoke: `.\scripts\smoke.ps1 -Config Release` (SOFT admin cases OK)
- [ ] Manual once: `wintune tui --theme compact` and `wintune tray`
- [ ] `ARCH.txt` / `VERSION.txt` / `CHANNEL.txt` present after packaging
- [ ] `wintune version` matches the intended tag (set via `-DWINTUNE_VERSION=`)
- [ ] Explorer shows the WinTune icon on `wintune.exe` (Properties → Details)

## Package

```powershell
.\scripts\release.ps1 -Version 0.3.0
```

Produces:

- `dist/WinTune-<ver>-win-x64.zip` + `.sha256`
- `dist/WinTune-<ver>-win-arm64.zip` + `.sha256`

Optional installer (requires [Inno Setup](https://jrsoftware.org/isinfo.php)):

```powershell
.\scripts\installer.ps1 -Version 0.3.0 -Arch x64 -PackageFirst -SkipIfMissingInno
```

Channels and artifact matrix: [`channels.md`](channels.md).

## Tag + publish

```bash
git tag -a v0.3.0 -m "WinTune 0.3.0"
git push origin v0.3.0
```

Confirm the Release workflow uploaded both ZIPs and checksums.

## Release notes template

```markdown
## WinTune x.y.z

Native Windows performance diagnostics.

### Highlights
- …

### Downloads
| File | Arch | Notes |
|------|------|-------|
| `WinTune-x.y.z-win-x64.zip` | Intel/AMD | Most PCs |
| `WinTune-x.y.z-win-arm64.zip` | ARM64 | Snapdragon / WoA only |

Check `ARCH.txt` inside the ZIP before running.

### Verify
```powershell
Get-FileHash .\WinTune-x.y.z-win-x64.zip -Algorithm SHA256
# Compare to WinTune-x.y.z-win-x64.zip.sha256
```

### Install
1. Extract ZIP to e.g. `C:\Tools\WinTune`
2. Optional: run `Add-To-Path.cmd` (refuses if already on PATH; exit 1)
3. Verify the zip: `wintune checksum WinTune-<ver>-win-x64.zip`
4. `wintune doctor` or double-click `Launch-WinTune.cmd`
```

## Signing (optional)

See [`signing.md`](signing.md). Release CI runs `package.ps1 -SignIfConfigured`
and `sign.ps1` verify (unsigned soft-pass unless `WINTUNE_SIGN_ENABLED=true`).
Unsigned open-source builds are fine; SmartScreen may warn on first run until
reputation builds.
