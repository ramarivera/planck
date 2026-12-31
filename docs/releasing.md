# How to release Planck

A tag such as `v0.2.1` runs this fork's [Release workflow](../.github/workflows/release.yml). It builds the Blood host and viewer for Linux x86_64 and aarch64, Windows x64, Apple silicon and Intel Macs (cross-compiled on Apple silicon).

The workflow checks all seven files and writes `SHA256SUMS.txt` before publishing a [fork release](https://github.com/ramarivera/planck/releases). The downloads on planck.gg belong to upstream.

## Release files

| File | Built by | Job |
|---|---|---|
| `planck-<v>-macos-arm64.dmg` | `scripts/release-blood-macos.sh --arch arm64` | `macos` |
| `planck-<v>-macos-amd64.dmg` | `scripts/release-blood-macos.sh --arch amd64` | `macos` |
| `planck-<v>-windows-x64-setup.exe` | `scripts\bundle-blood-windows.ps1 -Installer` (Inno Setup, `packaging/windows/Planck.iss`) | `windows` |
| `planck-<v>-windows-x64.msi` | the same script (WiX 5, `packaging/windows/Planck.wxs`) | `windows` |
| `planck-<v>-windows-x64.zip` | the same script: the portable app folder | `windows` |
| `planck-<v>-linux-x86_64.tar.gz`, `planck-<v>-linux-aarch64.tar.gz` | `scripts/bundle-blood-linux.sh` | `linux` |
| `SHA256SUMS.txt` | the `publish` job | `publish` |

The release has exactly one `.exe`, the Windows installer. The `publish` job fails on any file it does not expect.

No release file contains a driver. The virtual audio drivers (`drivers/audio/windows`, `drivers/audio/darwin`) and SudoVDA stay separate and experimental. The spike programs (`cmd/spike-*`, `cmd/planck-spike2`) and developer tools (`cmd/planck-trace`, `cmd/planck-vdd`) are never built for a release.

## Secrets (one time)

Signing is optional: without the secrets, the workflow builds and publishes unsigned files and logs a warning. Gatekeeper can block downloaded unsigned builds, and SmartScreen warns about the unsigned installer. Set the secrets before the first public release.

Set each secret on `ramarivera/planck` (Settings › Secrets and variables › Actions, or `gh secret set NAME --repo ramarivera/planck`). Keep each source in 1Password and set it from there with `op read`, checking that `op read` printed a value first: `gh secret set` also accepts empty input.

### macOS: all five or none

| Secret | Contents | Format |
|---|---|---|
| `MACOS_CERTIFICATE_P12` | The Developer ID Application certificate with its private key | base64 of the `.p12` file, one line |
| `MACOS_CERTIFICATE_PASSWORD` | The password of that `.p12` | text |
| `APPLE_API_KEY_P8` | An App Store Connect API key, for notarization | the text of `AuthKey_<key id>.p8`, with its `-----BEGIN PRIVATE KEY-----` lines |
| `APPLE_API_KEY_ID` | The key ID of that API key | 10 characters, such as `ABC123DEFG` |
| `APPLE_API_ISSUER_ID` | The issuer ID of the App Store Connect team | a UUID |

The job refuses to run when only some of the five are set.

1. **Export the certificate.** In Keychain Access, under **login › My Certificates**, select only the `Developer ID Application: …` certificate that Planck ships under, choose **File › Export Items**, keep **Personal Information Exchange (.p12)**, save it outside the repository, and set a password.
2. **Create the API key.** At <https://appstoreconnect.apple.com/access/integrations/api>, on **Team Keys**, add a key with the **Developer** role. Download the `.p8` (Apple allows one download), and copy its **Key ID** and the **Issuer ID** at the top of the page.
3. **Store the secrets.**

   ```sh
   base64 -i developer-id.p12 | tr -d '\n' | gh secret set MACOS_CERTIFICATE_P12 --repo ramarivera/planck
   gh secret set MACOS_CERTIFICATE_PASSWORD --repo ramarivera/planck
   gh secret set APPLE_API_KEY_P8 --repo ramarivera/planck < AuthKey_ABC123DEFG.p8
   gh secret set APPLE_API_KEY_ID --repo ramarivera/planck --body ABC123DEFG
   gh secret set APPLE_API_ISSUER_ID --repo ramarivera/planck --body <issuer id>
   rm developer-id.p12
   ```

   From 1Password instead, for example: `op read "op://Personal/<item>/AuthKey.p8" | gh secret set APPLE_API_KEY_P8 --repo ramarivera/planck`.

The workflow signs with the one `Developer ID Application` identity in the `.p12`. If the file holds several, set the repository **variable** (not secret) `MACOS_SIGN_IDENTITY` to the full name, such as `Developer ID Application: Example LLC (TEAMID1234)`.

### Windows: optional

| Secret | Contents | Format |
|---|---|---|
| `WINDOWS_CERTIFICATE_PFX` | A code-signing certificate with its private key | base64 of the `.pfx` file, one line |
| `WINDOWS_CERTIFICATE_PASSWORD` | The password of that `.pfx` | text |

```sh
base64 -i codesign.pfx | tr -d '\n' | gh secret set WINDOWS_CERTIFICATE_PFX --repo ramarivera/planck
gh secret set WINDOWS_CERTIFICATE_PASSWORD --repo ramarivera/planck
```

With both set, `signtool` signs `planck-client.exe`, `planck-host.exe`, the embedded service setup helper and both installers, timestamped by DigiCert.

### Telemetry: optional

| Secret | Contents | Format |
|---|---|---|
| `PLANCK_TELEMETRY_APP_ID` | The TelemetryDeck App ID of the official app | the App ID from the TelemetryDeck dashboard, a UUID |

```sh
gh secret set PLANCK_TELEMETRY_APP_ID --repo ramarivera/planck --body <app id>
```

It is a secret, not a repository variable. Each build job passes it to its bundle script as `PLANCK_TELEMETRY_APP_ID`, which sets `internal/telemetry.DefaultAppID` with `-ldflags -X`. The Blood scripts (`scripts/bundle-blood-*`) write it into their copy of `blood/pkg/telemetry/stamp.blood` instead, and the official mark into `blood/pkg/version/stamp.blood`. Unset, the release files send no telemetry. A run that publishes also sets `PLANCK_OFFICIAL_BUILD=1` (`internal/version.OfficialBuild`), so its files send release signals. A dry run's files send test signals, which TelemetryDeck shows only in test mode. The README's Privacy section says what the signals hold.

## Dry run

A dry run builds every file on clean runners, signs nothing, sends nothing to Apple, and publishes nothing. The files and `SHA256SUMS.txt` stay on the run as artifacts (`release-macos`, `release-windows`, `release-linux-x86_64`, `release-linux-aarch64`, `sha256sums`).

```sh
gh workflow run release.yml --repo ramarivera/planck --ref <branch>
gh run watch --repo ramarivera/planck
```

In the browser: **Actions › Release › Run workflow**, with **dry_run** checked. The optional **version** input stops the run unless `internal/version/version.go` (and `blood/pkg/version/version.blood`, verified by `scripts/version.sh`) has that version.

## Make a release

1. Set the same version in `internal/version/version.go` and `blood/pkg/version/version.blood` (verified by `scripts/version.sh`, including prereleases such as `0.3.0-rc.1`). The tag must be `v<version>`. Regenerate the committed Windows `.syso` resources, which are used by the Go reference build and verified byte-for-byte by both the Go and Blood `winres` tests (prerelease suffixes are stripped for the numeric fixed file version while preserved in `ProductVersion`/`FileVersion`):

   ```sh
   go run ./scripts/winres generate
   ```

2. **Write the notes.** Move the lines under `## [Unreleased]` in `CHANGELOG.md` into a new `## [<version>]` section (for example `## [0.2.1]` or `## [0.3.0-rc.1]`). The workflow publishes that exact section as the release notes and stops when it is missing.
3. Run the native checks with `mise run test` and the Go checks below. Include both version files, both Windows resources and the changelog in the release PR.

   ```sh
   CGO_ENABLED=0 go vet ./...
   CGO_ENABLED=0 go test ./cmd/... ./internal/... ./pkg/...
   ```

4. **Dry-run** from `main` (above) if the packaging changed since the last release.
5. **Tag and push.**

   ```sh
   git tag v0.1.0
   git push origin v0.1.0
   ```

   Or dispatch the workflow with **dry_run** unchecked: it creates the tag `v<Version>` at the head of the branch you run it on.

6. Verify that the fork release holds all seven files in the table plus `SHA256SUMS.txt`.

A version with a suffix (`0.2.0-rc.1`) is published as a prerelease and never becomes the latest release.

## When something fails

- **A build job fails:** nothing was published (the `publish` job needs every build). Fix the cause on `main`; if the tag already points to the old commit, delete the tag (`git push origin :refs/tags/vX.Y.Z`, then `git tag -d vX.Y.Z`), and tag again.
- **The `publish` job fails after creating the draft:** the draft is not public. Run the failed job again; it deletes the draft and creates it again.
- **A published release is wrong:** the workflow never changes a published release. Make a new version. Mark the faulty release as a prerelease in GitHub to take it out of the fork's latest downloads.

## Build the release files locally

```sh
scripts/bundle-blood-linux.sh                                  # one tarball on each native Linux architecture
```

On Windows (PowerShell):

```powershell
# With Inno Setup 6 and a .NET 9+ SDK:
dotnet tool install --global wix --version 5.0.2 --allow-roll-forward
powershell -ExecutionPolicy Bypass -File scripts\bundle-blood-windows.ps1 -Installer
```

### macOS: build and check both DMGs

Run on an Apple silicon Mac with Blood and Xcode. For a local test, sign the app ad hoc and leave the disk image unsigned. Neither command uploads anything to Apple.

```sh
PLANCK_RELEASE_DIR=dist scripts/release-blood-macos.sh --arch arm64 --skip-sign --skip-notarize
PLANCK_RELEASE_DIR=dist scripts/release-blood-macos.sh --arch amd64 --skip-sign --skip-notarize
(cd dist && shasum -a 256 -c *.dmg.sha256)
```

For distribution, export `PLANCK_SIGN_IDENTITY` (the Developer ID Application identity) and either `PLANCK_NOTARY_PROFILE` (a `notarytool` keychain profile from `xcrun notarytool store-credentials`) or `APPLE_API_KEY_PATH`, `APPLE_API_KEY_ID` and `APPLE_API_ISSUER_ID`. Run both builds without the skip flags. `--skip-notarize` alone keeps signing enabled but skips notarization and Gatekeeper assessment. In noninteractive sessions (CI or SSH), unlock the signing keychain (`security unlock-keychain`), grant `codesign` partition access (`security set-key-partition-list -S apple-tool:,apple: ...`), and ensure the keychain is in the user search list (`security list-keychains -d user -s ...`) so `codesign` does not hang on a GUI prompt; prefer the App Store Connect API key variables over a keychain notary profile in noninteractive runs.

Both macOS bundle scripts (`scripts/bundle-blood-macos.sh` and `scripts/bundle-macos.sh`) sign `planck-host` before `Planck.app` and verify the nested signatures. `scripts/release-blood-macos.sh` delegates to `scripts/release-macos.sh` with `PLANCK_BUNDLE_SCRIPT=scripts/bundle-blood-macos.sh` and defaults `PLANCK_RELEASE_DIR` to `dist/blood` (override with `PLANCK_RELEASE_DIR=dist` as above). It notarizes and staples the app before packaging it with `create-dmg` or, if unavailable or unsuccessful, `hdiutil`. It verifies the image, signs it, verifies its signature and submits it separately to Apple. Both submissions must return `Accepted`, pass `stapler validate` after stapling and pass `spctl` assessment. The final DMG and its SHA-256 sidecar go in `$PLANCK_RELEASE_DIR` (`dist/blood/` by default for Blood, `dist/` for Go), both git-ignored.

The custom Finder background is `packaging/macos/background.tiff`: 600×400 at 72 dpi and 1200×800 at 144 dpi, both 600×400 points. Mount each image and check the arrow lines up between the app and Applications at y=190; a plain window indicates the `hdiutil` fallback.

**Install:** Drag `Planck.app` to Applications. No `.pkg` or system driver is required for normal streaming. On the host, grant Screen & System Audio Recording for ScreenCaptureKit and system audio, and Accessibility for remote input. Audio capture uses a Core Audio process tap when available and falls back to ScreenCaptureKit. On the client, allow Microphone if forwarding voice. To present that voice as an input to other apps on a Mac host, install a compatible virtual audio device separately. The experimental `drivers/audio/darwin` plug-in is not in the DMG. An installer would not replace the user's macOS privacy grants.

### Build the Blood release files

Local builds write to `dist/blood/` by default. The release jobs install the compiler pinned in `workspace.blood` and verify the archive against [the pinned checksums](../.github/actions/setup-blood/checksums.txt). Update the checksums alongside the compiler version.

```sh
scripts/bundle-blood-linux.sh                                   # on Linux, for its own architecture
scripts/release-blood-macos.sh --skip-sign --skip-notarize      # on an Apple silicon Mac
scripts/test-blood-bundle.sh <folder with both programs>        # versions, headless window, a 5 s loopback stream
```

On Windows:

```powershell
powershell -ExecutionPolicy Bypass -File scripts\bundle-blood-windows.ps1 -Installer
powershell -ExecutionPolicy Bypass -File scripts\test-blood-bundle-windows.ps1     # the same checks on the zip, with only Windows on PATH
```

- **Names.** `planck_gui` is installed as `planck-client`. It holds the command line of `planck_client` too, so there is one program, as with Go. Any argument that isn't a flag of the window goes to the command line.
- **Version.** `scripts/stamp-blood-version.sh <source copy> [commit] [build date]` writes `COMMIT`, `BUILD_DATE`, and `OFFICIAL` into `blood/pkg/version/stamp.blood` and `APP_ID` into `blood/pkg/telemetry/stamp.blood` of a copy of the source (never modifying the checkout itself), since Blood has no `-ldflags -X`. `-version` prints the same text as Go. Change the version in `internal/version/version.go` and `blood/pkg/version/version.blood` together and re-run `go run ./scripts/winres generate`; `scripts/version.sh`, `TestBloodVersion`, and the Go/Blood `winres` tests all enforce parity (including prereleases such as `0.3.0-rc.1`).
- **Libraries.** `scripts/build-blood-deps.sh` builds OpenSSL, ngtcp2 and Opus from pinned sources as static libraries, and takes wgpu-native's published one for Linux. The programs then load only what the system provides, and the bundle scripts fail on anything else. `scripts/blood-licenses.sh` copies the Blood toolchain, MyGo, font, and (on Linux) `wgpu-native`/`wayland-protocols` licences into `licenses/` (`Contents/Resources/licenses` on macOS), handling both direct toolchain folders and `<toolchain>/bin` or symlinked layouts. When an OpenSSL, ngtcp2 or Opus security fix comes out, change its version and SHA-256 there and release again. After a wgpu-native change, regenerate `packaging/licenses/wgpu-native-*.txt` too.
- **Linux.** The programs are compiled in a Debian 12 container (`packaging/linux/blood-build.Dockerfile`), so they run with glibc 2.35 or later (`--native` builds on the host for its own glibc). They need the system's display, sound and graphics libraries, which `packaging/linux/README-blood.txt` lists. Each tarball includes `install.sh` (`scripts/install-blood-linux.sh`), which installs the prebuilt binaries, desktop entry, icons, fonts, and licences to `~/.local` (or `--prefix DIR`, plus optional `--systemd` user unit) without requiring Blood on the target machine. From a source checkout, `make install` / `scripts/install-linux.sh` builds with Blood and installs the same layout (use `PREFIX=...` for custom prefixes, or `make install-go` / `scripts/install-go-linux.sh` for Go). An aarch64 tarball has to be built on aarch64 Linux. A container on an Apple silicon Mac will do: build `packaging/linux/blood-build.Dockerfile` there, and in it run `scripts/bundle-blood-linux.sh --native` with Blood's `linux-arm64` toolchain on `PATH`. It takes two minutes and less than 3 GB.
- **Old CPUs.** Blood compiles for AVX2, or on ARM Linux for ARMv8.2, by default. The bundle scripts set `BLOOD_CPU` to `x86-64` on Linux and Windows and to `generic` for aarch64 Linux, so a release starts on any CPU of its kind, as Go's does. Error correction picks AVX2 or SSSE3 at run time (`blood/pkg/transport_core/gf256_shim.c`); encryption finds the AES instructions by itself. The Linux script then starts both programs on an emulated old CPU and fails if one doesn't.
- **macOS.** `PLANCK_SIGN_IDENTITY`, notarization and the skip flags work as above. On Intel Mac (`--arch amd64`) cross-builds, `scripts/bundle-blood-macos.sh` passes `--target x86_64-apple-darwin --strip-blame` and `BLOOD_CPU=x86-64` to work around Blood 0.0.22's cross-shard x86_64 Mach-O trap-site subtraction relocation error (fixed upstream in Blood v0.0.24); CI also exercises the x86_64 client and host under Rosetta 2. Because Blood 0.0.22 ships only a `macos-arm64` host compiler, Intel Mac Blood builds cross-compile on Apple silicon; on an Intel Mac, `scripts/install-macos.sh` (and `make install` / `make install-blood`) installs that verified Intel Blood `.dmg` or `.app` bundle (`--bundle`, `PLANCK_APP_BUNDLE`, or staged under `dist/blood/` / `dist/`), checks sibling `.sha256` or `--sha256`/`PLANCK_BUNDLE_SHA256`, preserves valid Developer ID signatures unless overridden, and requires explicit `--go` (or `make install-go` / `make install-go-no-launch`) for the Go reference build.
- **Windows.** `scripts\build-blood-deps-windows.ps1` builds the same pinned libraries, once, in about ten minutes (requiring Visual Studio C++ tools with CMake/Ninja and a Windows Perl such as Strawberry Perl; NASM is fetched and verified automatically). `scripts\bundle-blood-windows.ps1` resolves `blood.exe` from `PATH` whether it lives in `<toolchain>\bin\blood.exe` or `<toolchain>\blood.exe`, and links Microsoft's static `vcruntime` so the programs carry no DLL (failing if any non-Windows DLL is referenced). Blood takes no linker option for a program without a console, so the script passes it in `_LINK_`, which the linker reads. Blood also links its own name and version into every program, which `blood/cmd/planck_winres` replaces with Planck's icon and version before signing (stripping any `-rc.1` suffix for the numeric fixed version). Both builds use the same installer IDs in `packaging/windows`, so a Blood installer upgrades a Go install and vice versa. For checkout installs via `scripts\install-windows.ps1`, set `PLANCK_APP_DIR` to an already-built or unpacked Blood `Planck` folder to install without rebuilding, or pass `-GoBuild` (`make install-go`) to build the Go reference explicitly.
- **Windows service.** `scripts\test-windows-service-blood.ps1` tests the service on a real machine under names of its own. `scripts\test-windows-installers.ps1 -Dist dist\blood -WixArgs '-d','LicensesDir=licenses'` installs the packages for real, so it only runs on a disposable GitHub runner.

### Windows deployment

Without `-Installer` the script builds just the portable zip. With it, each of the three outputs gets a local `.sha256` after signing. CI publishes one combined `SHA256SUMS.txt`, not the sidecars.

- The EXE offers all users by default (`/ALLUSERS`, one elevation request). Uncheck the recommended service task or use `/MERGETASKS="!service"` for app-only setup. `/CURRENTUSER` uses `%LOCALAPPDATA%\Programs\Planck` without a service or elevation.
- MSI installs both programs in `%ProgramFiles%\Planck` for all users (`ALLUSERS=1`). For managed app-only deployment use `msiexec /i planck-<v>-windows-x64.msi ADDLOCAL=App /qn` from an elevated shell. The default features are `App,Service`. Uninstall before switching between machine-wide EXE and MSI.
- `PlanckHost` runs automatically as LocalSystem with restart recovery. The service owns hosting, including input on elevated windows and capture of the secure desktop. On first setup it copies host settings, keys and pairings from the installing administrator's `%APPDATA%\planck`. MSI only imports the initiating administrator's active console profile, not another user's data during unattended deployment. Keep a backup before upgrading. `%ProgramData%\Planck\host` is restricted to SYSTEM and Administrators and survives uninstall. A legacy `Planck Host` task is retired only after the worker signals readiness. If handover fails, check `host\logs` and the task before retrying.

- Upgrades keep the service command line, config path, start mode and stopped/running state. Canceling setup restores the previous run state. With an active console, check `host.ready` in the service config directory; without one, the service waits for a console session.

For an install of your own checkout rather than a release, see [Local development install](../README.md#local-development-install).
