# Planck

> [!WARNING]
> **Blood port in progress (`ramarivera/planck` fork):** This fork is porting Planck from Go to [Blood](https://github.com/anomalyco/blood) (pinned at `0.0.22`). **Blood is early pre-alpha, and Blood's own cryptography (`std.crypto`) and TLS (`pkg/tls`) are unaudited** — do not rely on them for production security guarantees. See [docs/blood-port/package-map.md](docs/blood-port/package-map.md) and [docs/perf/blood-port-baseline.md](docs/perf/blood-port-baseline.md).

This fork builds Planck's host and native desktop client in Blood by default. [Build from source](#build-from-source) to try them. The [release workflow](docs/releasing.md) packages Blood for all supported platforms (Linux x86_64 and aarch64, Windows x64, Apple silicon and Intel Macs, with Intel Mac DMGs cross-compiled on Apple silicon). On Intel Macs, `scripts/install-macos.sh` installs a verified Intel Blood bundle built on Apple silicon instead of silently falling back to Go (pass `--go` or use `make install-go` to build the Go reference explicitly). The Go programs remain available for comparison.

- **Website:** [planck.gg](https://planck.gg)
- **License:** [Apache-2.0](LICENSE)

## Downloads

This fork's Blood release bundles are published on the [fork Releases](https://github.com/ramarivera/planck/releases) page with `SHA256SUMS.txt`, using the same seven release filenames below:

- **Windows x64:** `planck-<version>-windows-x64-setup.exe`, `planck-<version>-windows-x64.msi`, and portable `planck-<version>-windows-x64.zip`.
- **macOS 14+ (Apple silicon and Intel):** `planck-<version>-macos-arm64.dmg` and `planck-<version>-macos-amd64.dmg` (Intel DMGs are cross-compiled with Blood on Apple silicon).
- **Linux x86_64 and aarch64:** `planck-<version>-linux-x86_64.tar.gz` and `planck-<version>-linux-aarch64.tar.gz`, carrying the native Vulkan desktop client, headless host, fonts, licences, and `./install.sh` (no Blood toolchain required on the target machine).

### Upstream Go downloads

| Platform | File |
|---|---|
| Windows 10 (2004) or later, x64 | [Installer](https://planck.gg/api/download?platform=windows) (`planck-<version>-windows-x64-setup.exe`), machine-wide `planck-<version>-windows-x64.msi`, or portable `planck-<version>-windows-x64.zip` |
| macOS 14 or later | [Apple silicon DMG](https://planck.gg/api/download?platform=macos) (`planck-<version>-macos-arm64.dmg`), or `planck-<version>-macos-amd64.dmg` for Intel Macs |
| Linux x86_64, aarch64 (beta) | [Tarball](https://planck.gg/api/download?platform=linux) (`planck-<version>-linux-x86_64.tar.gz` or `aarch64`): GTK 4 desktop client and headless host for X11 and Wayland (verified in CI, not yet tested on bare-metal hardware) |

The `planck.gg` links and [upstream Releases](https://github.com/planckdotgg/planck/releases) page contain the upstream Go programs, with `SHA256SUMS.txt`.

The Windows installer defaults to all users. Accept the UAC prompt and keep the recommended Planck Host service selected to stream the secure desktop and control elevated apps. The service starts automatically, independently of the Hosting switch. For a client-only PC, uncheck the service. Without administrator rights, choose **Install for me only** in the EXE or use the portable zip. Both installers include `planck-client.exe` (the app) and `planck-host.exe` (a command-line host for headless machines). The macOS app holds both in `Planck.app/Contents/MacOS/`.

## What it does

- **Stream a desktop or a game** across Windows, macOS, and Linux (beta). Any client can also host from its **Hosting** switch.
- **Hardware encode on every major GPU:** NVIDIA NVENC, AMD AMF and Intel oneVPL (Quick Sync) on Windows, VideoToolbox on macOS, and NVENC or VA-API on Linux (beta). Codecs are HEVC, AV1 and H.264, with 4:4:4 chroma and 10-bit HDR10 where the GPU supports them.
- **Low-latency transport:** encrypted UDP media with adaptive forward error correction and rate control. QUIC carries control and pairing.
- **Tailscale-aware:** finds your own devices on your tailnet, sizes packets for its MTU, and prefers a direct LAN path when both ends share one.
- **Audio, microphone, gamepads, keyboard, mouse and clipboard** go both ways where the platform allows.
- **Pairing** with a 6-digit PIN, or no PIN between two devices of the same Tailscale user.

## Privacy: anonymous usage telemetry

Planck sends a few anonymous signals to [TelemetryDeck](https://telemetrydeck.com), so its developers can see how many people use it and which codecs and kinds of route their streams take. It is on by default. Turn it off in **Settings › General › Anonymous usage telemetry**. Off takes effect at once and drops any signals still waiting to be sent. The switch also covers `planck-host` on the same machine; on a machine without the app, run `planck-host -no-telemetry`, or set `"telemetryEnabled": false` in `client.json` in Planck's config folder.

There are four signals: `app.installed` (once per install), `app.launched`, `session.started` and `session.ended`. Each holds only these fields:

| Field | What it is |
|---|---|
| `clientUser` | The SHA-256 of a random ID that Planck makes on first use and keeps on the device (`telemetry.json` in the config folder). TelemetryDeck hashes it again with a salt. It is not linked to you, your accounts or your hardware. |
| `sessionID` | A random ID for each launch |
| `os`, `arch`, `platform` | For example `windows`, `amd64`, `desktop` |
| `appVersion`, `buildChannel` | For example `0.1.0`, `release` |
| `mode` | `client` or `host`: the side of the stream |
| `codec` | Only in `session.*`: `h264`, `hevc`, `av1`, `pyrowave` or `unknown` |
| `transportKind` | Only in `session.*`: `lan`, `tailscale_direct`, `tailscale_relay` or `unknown` |

Planck never sends host or device names, IP addresses, Tailscale addresses or identities, usernames, window titles, screen content, audio, input, clipboard contents, or pairing PINs and keys. TelemetryDeck sees your IP address, as any server does, and its [privacy FAQ](https://telemetrydeck.com/docs/guides/privacy-faq/) says it never stores IP addresses.

A build from source sends nothing: only the release builds carry a TelemetryDeck App ID. A source build given one with `PLANCK_TELEMETRY_APP_ID` marks its signals as test signals. `planck-client -headless` never sends telemetry. The same holds for the Blood programs. They check the server's certificate and name against the system's trusted certificates before they send, and send nothing where that fails or where `HTTPS_PROXY` asks for a proxy, which they can't use.

## Experimental drivers (not installed)

The release files contain no drivers. These are separate, optional, and experimental. Install them only to test them:

- **Planck Virtual Audio**, a virtual speaker and microphone that carries the client's microphone into games and voice chat on the host. The Windows kernel driver is in [`drivers/audio/windows`](drivers/audio/windows/README.md) and the macOS HAL plug-in in [`drivers/audio/darwin`](drivers/audio/darwin/README.md). Without it, the host uses Steam Streaming Microphone, VB-CABLE or BlackHole if one is installed.
- **SudoVDA** (Windows, a third-party virtual display driver), which lets the host stream at the client's resolution and refresh rate on a display that does not exist. Planck uses it when it is installed and falls back to a real display when it is not.

## Build from source

Put [Blood](https://github.com/anomalyco/blood) 0.0.22 on your PATH. The first build fetches the locked packages and builds the pinned native libraries. Use Git, the native tools below and GNU Make. Make is optional on Windows.

| Platform | Tools | `make build` output under `dist/blood/` |
|---|---|---|
| Linux x86_64 or aarch64 | Clang, Wayland protocols and the [desktop development packages](packaging/linux/blood-build.Dockerfile) | A tarball (`planck-<version>-linux-<arch>.tar.gz` + `.sha256`) for this machine's architecture and glibc |
| macOS 14 or later, Apple silicon | Xcode command line tools | `macos-arm64/Planck.app`, signed ad hoc unless you set `PLANCK_SIGN_IDENTITY` (`scripts/bundle-blood-macos.sh --arch amd64` cross-builds `macos-amd64/Planck.app`) |
| Windows x64 | Visual Studio C++ tools with CMake and Ninja, Windows Perl (such as Strawberry Perl) | Portable zip (`planck-<version>-windows-x64.zip` + `.sha256`) and `windows-x64/Planck/` |

```sh
make build
make test
```

On Linux, `make test` runs without a GPU. The two window tests need a render node or a Vulkan driver selected with `VK_DRIVER_FILES`, such as Mesa Lavapipe. To include the live Radeon tests, run `PLANCK_LIVE_RADEON_TEST=1 make test`. They expect the first render node to use amdgpu with VA-API H.264 and HEVC encode, decode and DMA-BUF export.

With mise, use `mise run build` and `mise run test`. On Windows these tasks call PowerShell directly. To run them without mise or Make, use the following commands.

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File scripts\bundle-blood-windows.ps1
powershell -NoProfile -ExecutionPolicy Bypass -File scripts\test-blood-windows.ps1
```

To stream a generated picture between the two built programs, see [testing the release files](docs/releasing.md#build-the-blood-release-files). The same page covers Linux builds for older distributions, the macOS DMG and Windows installers.

`planck-client -version` and `planck-host -version` print the version. `planck-client -headless` streams without a window and prints latency figures. Use `-help` for the options.

### Go reference

Blood 0.0.22 ships a `macos-arm64` compiler only, so compiling Blood for Intel Macs requires cross-building on Apple silicon (`--arch amd64`); on an Intel Mac, `scripts/install-macos.sh` installs that verified Intel Blood bundle (`--bundle`) instead of silently falling back to Go. For explicit Go source builds or comparisons, install the Go version in `go.mod` and use `make build-go`, `make test-go`, `make install-go`, `make install-go-no-launch`, `scripts/install-go-linux.sh`, `scripts/install-macos.sh --go`, or `scripts\install-windows.ps1 -GoBuild`. `make build-go` writes both programs to `dist/go/`. The [Go release scripts](docs/releasing.md) are still available.

The `cmd/spike-*` and `cmd/planck-spike2` programs are Phase 0 experiments, and `cmd/planck-trace` and `cmd/planck-vdd` are developer tools. None of them ship.

## Local development install

The normal installers install the Blood client and host on Linux, macOS (compiled on Apple silicon for `arm64` and cross-built `amd64`, or installed from a verified Apple-silicon-built Blood `.dmg`/`.app` bundle on Intel Macs via `--bundle`, `PLANCK_APP_BUNDLE`, or staged files under `dist/blood/` or `dist/`) and Windows x64. On Intel Macs, `scripts/install-macos.sh` never silently falls back to Go; pass `--go` or run `make install-go` to build the Go reference explicitly. The same defaults apply when you run `scripts/install-linux.sh`, `scripts/install-macos.sh` or `scripts/install-windows.ps1` directly. Use `make install-go` to install the reference build instead.

```sh
make install              # macOS: /Applications/Planck.app, then launches it
make install-no-launch    # same, without launching
make install-blood        # macOS only: explicit Blood install wrapper
make install-go           # explicit Go reference install (Linux, macOS, Windows)
```

`mise run install` uses the same Blood defaults without launching the client.

On Linux, there are two Blood install paths that produce the same layout under `~/.local` (binaries, desktop entry, icons, fonts, and licences):

- **Release tarball (no Blood toolchain needed):** unpack `planck-<version>-linux-<arch>.tar.gz` and run `./install.sh` (supports `--prefix DIR`, `--systemd` for `~/.config/systemd/user/planck-host.service`, and `--arch x86_64|aarch64`).
- **Source checkout:** run `make install` (or `scripts/install-linux.sh` / `scripts/install-blood-linux.sh` directly, with `--prefix DIR` or `--systemd`). To install elsewhere with Make, run `make install PREFIX=/path/to/planck`; `PREFIX` is passed literally, custom prefixes outside XDG data paths get an explicit icon path in `planck.desktop`, and running binaries are replaced atomically. Use `make install-go` (also honoring `PREFIX=...`) or `scripts/install-go-linux.sh` for the Go reference build. Blood and Go use the same installed names, so installing one over the other replaces it.

On macOS, the installer verifies the new app before stopping the running copy. For a Developer ID installation, it checks that both the app and the host keep their signing team and designated requirements. This lets macOS recognize the same programs after an update. Use `--identity`, `PLANCK_SIGN_IDENTITY` or a git-ignored `.env.local` to choose a signing identity. With no override, a prebuilt bundle keeps a valid Developer ID signature, while a source build (or ad hoc bundle) uses the only Developer ID Application identity in your keychain. If there are several, choose one explicitly. If there are none, an ad hoc build can go into a separate `--dest`. On Intel Macs, pass `--bundle /path/to/planck-<version>-macos-amd64.dmg` (or a `Planck.app`, or set `PLANCK_APP_BUNDLE`); a sibling `<file>.sha256` is verified automatically, or pass `--sha256 FILE|HEX` (`PLANCK_BUNDLE_SHA256`) with a hex digest, `.sha256` sidecar, or `SHA256SUMS.txt`. `make install-blood` invokes `scripts/install-blood-macos.sh`; `make install-go` and `make install-go-no-launch` pass `--go` and reject conflicting `--bundle`/`PLANCK_APP_BUNDLE`/`--sha256` settings. See `scripts/install-macos.sh --help`.

For repeated tests on the project's Mac mini, run these tasks in the signed-in user's session.

```nu
mise run mac-mini:install
mise run mac-mini:launch
```

The first task installs the Blood build at `/Applications/Planck.app` without launching it. The second verifies that exact app and opens it with Tailscale disabled. Quit any running Planck client first, since macOS can't apply new launch arguments to an existing process. Both tasks require the project's Developer ID team for `gg.planck.app` and `gg.planck.app.host`. Use the installed app for privacy permissions. Keep isolated builds in their own directories.

macOS can approve Planck.app while denying Screen Recording to the separate `planck-host` executable. To host without a window under the app's own identity, launch the signed app through Launch Services with `-host` as its first argument. The remaining arguments are the usual `planck-host run` flags. The app still checks macOS permission before sharing a display. For interactive use, the Hosting switch runs under the same identity and lets you stop the stream from the app.

On Windows, use the [release packages](docs/releasing.md#windows-deployment) (`planck-<version>-windows-x64-setup.exe`, `planck-<version>-windows-x64.msi`, or portable `planck-<version>-windows-x64.zip`) for normal end-user installs, or choose one of these PowerShell commands from a checkout:

```powershell
make install  # client and host service, in an elevated shell
powershell -ExecutionPolicy Bypass -File scripts\install-windows.ps1 -HostMode none  # client only
```

By default `scripts\install-windows.ps1` builds Blood from source (resolving `blood.exe` from `PATH`, whether in `<toolchain>\bin` or `<toolchain>`). To install a prebuilt or unpacked Blood `Planck` folder (for example `dist\blood\windows-x64\Planck`) without rebuilding, set `PLANCK_APP_DIR` to that folder before running `scripts\install-windows.ps1`. Pass `-GoBuild` (or run `make install-go`) to build the Go reference instead (`PLANCK_APP_DIR` is ignored and Blood-only `fonts\`/`licenses\` files are cleaned up).

The client goes to `%LOCALAPPDATA%\Programs\Planck` with a Start Menu shortcut (pass `-LaunchClient` to launch afterwards, or `-Uninstall` to remove). The default host installation needs an elevated shell and installs `planck-host.exe` to `%ProgramFiles%\Planck` as the `PlanckHost` service. Use `-HostMode task` for a per-user scheduled task or `-HostMode none` to leave the host alone.

## License

Planck is licensed under the [Apache License 2.0](LICENSE). [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md) lists the parts that come from other projects.
