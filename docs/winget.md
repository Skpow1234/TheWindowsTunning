# Winget

**0.3.0** is in the Windows Package Manager community repository:

```powershell
winget install --id WinTune.WinTune -e
```

Source manifests for the next submission live in
[`packaging/winget/`](../packaging/winget/). They are not published
automatically. Submit them to
[microsoft/winget-pkgs](https://github.com/microsoft/winget-pkgs) after a stable
GitHub Release.

## Package identity

| Field | Value |
|-------|-------|
| PackageIdentifier | `WinTune.WinTune` |
| Command alias | `wintune` |
| Installer | Portable ZIP (`NestedInstallerType: portable`) |

## Before each submission

1. Tag and publish a release (`scripts/release.ps1` / Release workflow).
   Open the download URL before writing it into the manifest. A git tag is
   not a release asset until the Release workflow uploads the zip. The x64
   job publishes on its own; ARM64 assets are attached only when that job
   succeeds.
2. Fill hashes, URLs, and `PackageVersion` in one step (Phases 149–150).
   The script also expands each zip and fails if `wintune.exe` imports
   `VCRUNTIME140.dll` (static CRT gate):

```powershell
.\scripts\update-winget-hashes.ps1 -Version 0.4.0
# optional: -SkipArm64 when no arm64 asset was published
```

   Do not declare a `Microsoft.VCRedist` dependency; ship the `/MT` binary.
3. Confirm the drafts match the published tag (no `v` prefix).
4. Validate locally if you have the winget client tools:

```powershell
winget validate .\packaging\winget\
```

5. Open a PR under `manifests/w/WinTune/WinTune/<version>/` in `winget-pkgs`.
   Phase 155 turns this step into a post-release submission. It does not run
   on pull requests.

## Notes

- Only `wintune.exe` is registered as the portable command. Other ZIP files
  (`Launch-WinTune.cmd`, docs) remain in the extract folder but are not aliased.
- `LicenseUrl` uses the raw license file. GitHub's HTML blob page can return
  `ServiceUnavailable` during WinGet URL validation.
- Unsigned builds may show SmartScreen warnings; see [`signing.md`](signing.md).
