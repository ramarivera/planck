# Go -> Blood Package Map

Which Blood package under `blood/` replaces which Go package, and how far the port is. The Go code stays the reference and still ships.

## Status (2026-12-30)

Every shipped Go package has a Blood counterpart, and host and viewer stream to each other and to the Go programs. That is not the same as done. Some counterparts do less than Go, and some have never run on the hardware they are for. The pull requests named here hold the measurements.

### What works

- **Streaming in both directions with Go.** Pairing by PIN or Tailscale identity, video, audio, microphone, keyboard, mouse, controllers, clipboard and sending files to the host.
- **Hosts.** Linux on AMD, with X11 or Wayland (#119). macOS with VideoToolbox. Windows on AMD with HEVC, AV1 and H.264 (#118), on NVIDIA (#116) and with PyroWave on either (#121), with SudoVDA virtual displays, as an app or as the Planck Host service (#105).
- **The viewer app.** Hosts list that keeps itself current (#113), background connecting (#107), switching routes without losing the stream (#110, #112), video changes on a running stream (#111), immersive mode (#102), Auto-tune, settings and statistics. The stream has a window of its own (#139). Auto-tune shows where a run stopped. Statistics names the host's encoder and display (#201).
- **Immersive mode on Wayland.** In a private Hyprland session the host received the presses and releases for Ctrl+Q and F11. The viewer stayed open at the same size. This used a virtual keyboard and a separate X11 host display.
- **Go's look.** The stream button (#156), the stream menu (#159), the metrics window and Statistics (#160), the Hosts page (#162) and Settings (#163) follow Go's layout, with Planck's icons and typefaces (#150).
- **10-bit streams on Windows**, HEVC and AV1, shown in SDR as in Go (#174).
- **PyroWave in the viewer** on Windows (#141) and macOS (#142). A Windows Radeon 780M host streamed synthetic 720p YUV444 over Wi-Fi to an M4 Pro Mac mini. The headless viewer decoded 541 of 542 and 543 of 543 pictures in two 10-second runs. In the second run it decoded at 60.14 fps over 9.01 seconds, or 54.28 fps including startup. Linux has no PyroWave viewer.
- **Mac hosting.** On an M4 Pro mini, macOS granted Screen Recording to the signed app and denied it to the separate host executable. Starting Planck.app with `-host` used the existing grant. With a moving test pattern covering the physical display, the app captured and encoded 442 HEVC pictures at 1920×1080 in eight seconds. A local headless viewer decoded all 442 with no reported drops or loss. It measured 58.36 fps during decode and 55.25 fps including startup. Capture through decode took 4.65 ms at the median, 9.93 ms at p95 and 101.53 ms at p99. This was one run, with no matched Go measurement.
- **Mac display.** The stream thread commits its Metal layer before giving it to the window. On a Mac mini M4 Pro, Metal reported presentation times for 547 of 549 drawables during a live Windows PyroWave stream and 461 of 462 during fullscreen Auto-tune with a Linux HEVC host. All three trials entered direct mode and returned to the launcher at the end. Before this change, the viewer counted frames but Metal reported no presentation times in either run.
- **Keyboard recovery.** The Mac and Windows viewers each saved F8 in Settings. During live HEVC streams, a Linux test host discarded incoming control and media packets for 1.15 seconds. With the Mac viewer it released A after 501 ms and restored it 67 ms after packets resumed. With the Windows viewer those times were 499 ms and 71 ms. Both delivered the final keyup. These checks used events sent to Planck's window and a private X11 host display.
- **Mice that report places** instead of motion, as over a remote desktop, turn a game's camera on Windows (#167), by the pixels they moved (#176). That is on purpose unlike Go, whose camera turns many times too far. No real remote desktop has been tried.
- **Runs that leave Tailscale alone.** `-no-tailscale` keeps the viewer away from this machine's Tailscale (#161). Since then every live test run of the app has to use it.
- **The command line.** `-headless`, `-calibrate` and `-reset` in the same `planck-client` program as the window (#100), with Go's calibration report (#169).
- **Recovery.** A host whose display or encoder stops keeps its client and brings the picture back (#119).
- **Release files and installers** for Linux on x86-64 and ARM (#145), macOS on Apple silicon (#100) and Windows (#122), under Go's names. macOS files are unsigned.
- **Linux clipboard sharing.** Text goes both ways on X11 and Wayland with `-no-tailscale`. A copy made while the viewer reconnects goes only to that viewer. We also verified PNG bytes on X11 ([#212](https://github.com/ramarivera/planck/pull/212)).
- **Windows presentation.** On Zeph's Radeon 780M, the viewer now keeps the decoder's sample for repainting. In two 1080p60 HEVC runs the 95th percentile from the last packet to presentation was 0.98 and 0.99 ms. Go took 0.95 and 0.98 ms. PyroWave still needs a copy ([#210](https://github.com/ramarivera/planck/pull/210)).
- **Capture through decode.** On Zeph's real display (Radeon 780M, 2560x1600 at 165 Hz) a change on screen reaches the viewer, decoded, in 4.61 to 4.65 ms at the median, against Go's 4.57 to 4.64 ms, and the slowest 1% take 6.22 to 6.37 ms against 6.28 to 6.50 ms. The host reads input as fast as Go's (#147). It reads input from the start of a stream (#158) and while it changes displays (#170). With generated pictures the Radeon is still about 0.2 ms behind at the median. On Linux with VA-API it is as fast or faster: [measurements](../perf/blood-port-comparison.md).

### Platform limits

Go and Blood both offer PyroWave encoding only on Windows and show HDR10 only on macOS. The Windows viewer shows 10-bit streams in SDR. Its shader clips the edges to the visible picture even when the decoder allocated extra rows (#193).

On X11 both viewers copy the picture through main memory. Go uploads NV12 from a bitmap in `third_party/mygo/gpusurface/picture_linux.go`. Blood runs the stream on a separate thread (#172, #178). While the window is busy, sound and input continue but the picture waits for the window to draw.

### What still differs from Go

- **Windows startup.** On Zeph, the stream window sometimes opened slowly. Opening a second window during the AMD encoder check could also crash the app. See [#213](https://github.com/ramarivera/planck/pull/213) for the reproduction and fix.

### What is unproven

These still need a live check on the relevant hardware.

- NVIDIA encoding on Linux, and Intel encoding on Windows (#120). We have no such machines. The Intel encoder ran against a stand-in.
- Signing in over a real tailnet. A stand-in Tailscale daemon answered in the tests (#108, #114).
- Controller battery and connection on a real wireless controller.

Blood's own cryptography and TLS are unaudited. The gaps in Blood 0.0.22 itself, and how the port gets around them, are in [`gaps/`](./gaps/).

## Workspace Layout

`workspace.blood` at the repo root pins `toolchain: "0.0.22"` and includes `blood/pkg/**` and `blood/cmd/*`. Go and Blood coexist during the port so cross-implementation tests (Blood client ↔ Go host, Go client ↔ Blood host) verify wire compatibility continuously.

## Verified Blood `0.0.22` Capabilities & Gaps

| Blood `0.0.22` Library | What it covers | Known gap for Planck |
|---|---|---|
| `std.crypto` (unaudited) | AES-128-GCM, ChaCha20-Poly1305, SHA-256, HMAC, Ed25519, X25519, HKDF, `ct`, `Secret` | No X.509 ECDSA P-256 self-signed cert builder in `std.crypto` (OpenSSL or `pkg/tls` DER builder fills it). |
| `pkg/tls` (unaudited) | Pure-Blood TLS 1.3 + X.509 path validation | No client-cert mTLS or QUIC TLS integration. |
| `pkg/quic` | Interoperable QUIC v1 via `libngtcp2` + `libngtcp2_crypto_ossl` + OpenSSL 3.5+ (`sendmmsg`/`recvmmsg` batched UDP) | Explicitly omits mTLS client certs, peer leaf DER extraction, and `SSL_export_keying_material`; no Windows `Link` block yet. Planck adds `blood/pkg/quic_mtls` (narrow ngtcp2/OpenSSL shim + documented minimal gap proof). |
| `std.sys.Net`, `std.sys.Poll`, `std.tasks`, `std.sync` | UDP/TCP sockets, epoll/kqueue/WSAPoll, OS thread pools, atomics, mutexes, channels, `std.perf.now_ns` | Media thread scheduling priority (`SCHED_FIFO`/MMCSS/macOS QoS) and `SO_RCVBUF`/`SO_SNDBUF` tuning need small `extern service` OS calls. |
| `pkg/ui`, `pkg/ui/app`, `pkg/ui/desktop`, `pkg/objc` | Retained GPU native UI (Metal on macOS, Wayland/X11+wgpu on Linux, D3D12/Win32 on Windows), `objc` handles/blocks | `pkg/ui` itself delivers only left clicks, has no pointer lock and no system-key capture. `blood/cmd/planck_gui` adds those in C and Objective-C, and patches the toolkit on Linux (`scripts/blood-ui-linux-input.patch`). Linux needs `wgpu-native` v29. |
| `pkg/audio`, `pkg/image` | Pure-Blood DSP, resamplers, WAV/PNG/etc. | No live OS audio I/O (Pulse/PipeWire, CoreAudio, WASAPI) and no Opus codec (`libopus` via FFI). |
| `pkg/gpu` | Pure-Blood GPU fence/ring/LRU/row-layout abstractions | Hardware drivers (VA-API, NVENC/NVDEC, AMF, oneVPL, VideoToolbox, DXGI, Metal, D3D11) stay in platform FFI packages. |
| (none) | Reed-Solomon GF(2^8) FEC, HEVC bitstream parser, PyroWave wavelet codec, Tailscale LocalAPI, evdev/uinput/portal | Written directly in Blood (`std.simd` for RS FEC and PyroWave). |

## Package-by-Package Map

| Go Package(s) | Blood Package | Blood Library Coverage | Written in Blood | OS / GPU Driver Calls (FFI) |
|---|---|---|---|---|
| `internal/version` | `blood/pkg/version` | `std` | Version & protocol constants | None |
| `pkg/wire` | `blood/pkg/wire` | `std.bytes`, `std.text` | All 21 control messages, media/video/audio/input/rumble/clipboard/cursor/file/phase/probe codecs, golden hex tests | None |
| `pkg/fec` | `blood/pkg/fec` | `std.simd`, `std.bytes` | GF(2^8) Reed-Solomon (wire-compatible with `klauspost/reedsolomon`), adaptive `ParityPolicy`, slice/frame/partial reassembler | None |
| `pkg/ratectl` | `blood/pkg/ratectl` | `std.math`, `std.sys.ip` | GCC delay-gradient trendline, loss cap, per-path ceilings | None |
| `pkg/phaselock` | `blood/pkg/phaselock` | `std.math` | Display refresh phase estimator & capture pacing controller | None |
| `pkg/defaults` | `blood/pkg/defaults` | `std.json` | Pure host/client capability & profile resolver | None |
| `pkg/config` | `blood/pkg/config` | `std.json`, `std.sys.Fs`, `std.path` | `host.json`, `client.json`, paired peer fingerprint store, hostname, calibration store | OS hostname (`gethostname` / Darwin SCDynamicStore / Win32) |
| `pkg/discovery` | `blood/pkg/discovery` | `std.sys.Net`, `std.tasks` | LAN UDP beacons, unicast probes, multi-path racing | Multicast/broadcast socket opts (`setsockopt`) |
| `pkg/linkinfo` | `blood/pkg/linkinfo` | `std.sys.Fs`, `std.sys.Net` | Route/interface classification (wired/speed/MTU) | Linux netlink/sysfs; macOS `SCNetwork`/ioctl; Windows `GetIpForwardTable2`/`GetIfEntry2` |
| `pkg/tailscale` | `blood/pkg/tailscale` | `pkg/http` / `std.json`, `std.sys.Net` | LocalAPI status, peer list, WhoIs auth, tailnet routes | Unix domain socket (`tailscaled.sock`) / macOS app-group / Windows named pipe |
| `pkg/transport` | `blood/pkg/quic_mtls`, `blood/pkg/transport_core`, `blood/pkg/transport` | `std.crypto` (AES-128-GCM, ChaCha20-Poly1305, SHA-256, HMAC), `std.sys.Net`, `std.tasks`, `pkg/quic` patterns | Pinned-cert mTLS QUIC control stream (`planck-v1`), TLS 1.3 exporters, AEAD sealer/opener + replay window, UDP media session, pacer, impairment | `libngtcp2` + `libngtcp2_crypto_ossl` + OpenSSL 4.x (`quic_mtls`), UDP `sendmmsg`/`recvmmsg` & socket buffer tuning |
| `internal/clock`, `internal/rtprio`, `internal/bench`, `internal/synth`, `internal/telemetry` | `blood/pkg/clock`, `blood/pkg/rtprio`, `blood/pkg/bench`, `blood/pkg/synth`, `blood/pkg/telemetry` | `std.perf`, `pkg/http` | Monotonic clock, thread priority helpers, latency benchmark harness, BGRA/NV12/P010 synth pattern, TelemetryDeck client (#131) | `clock_gettime` / QPC / `mach_absolute_time`; `sched_setscheduler` / RTKit / `pthread_set_qos_class_self_np` / MMCSS |
| `pkg/codec/hevc` | `blood/pkg/codec_hevc` | `std.bytes` | Annex B NAL scanner, exp-Golomb reader, VPS/SPS/PPS/slice header & POC tracker | None |
| `pkg/gpu` | `blood/pkg/gpu` | `pkg/gpu` (layout/lease primitives where useful) | GPU adapter enumeration, LUID/vendor model, high-perf power hints | Linux `libdrm` `/dev/dri/renderD*` + sysfs; macOS Metal/IOKit; Windows DXGI + NVAPI |
| `pkg/capture`, `pkg/capture/hdrmath` | `blood/pkg/capture` | `std.math` | Capture `Frame`, `Format`, `Display`, `DMABuf`, HDR10 PQ/scRGB math | None (DMA-BUF fd wrapper on Linux) |
| `pkg/capture/display`, `pkg/capture/x11`, `pkg/capture/pipewire`, `pkg/capture/cursor` | `blood/pkg/capture_linux` | `std.sys.Poll` | X11 MIT-SHM + RandR, XDG Desktop Portal + PipeWire stream/SPA pod parser, XFixes cursor shape | `libxcb` (`shm`, `randr`, `xfixes`), `libdbus-1`, `libpipewire-0.3` |
| `pkg/capture/sck`, `internal/apple`, macOS platform I/O (`audio`, `input`, `gamepad`, `clipboard`, `power`, `player/present_darwin`, `pyrowave` Metal, `gpu`/`linkinfo` Darwin) | `blood/pkg/capture_darwin`, `blood/pkg/apple`, `blood/pkg/darwin_io` | `std.ffi` | ScreenCaptureKit display & audio tap capture, Darwin QoS/animator helpers, CoreAudio/CGEvent/IOHIDManager/NSPasteboard/IOPMAssertion, `CAMetalLayer` direct-to-display & HDR10 presenter, Metal PyroWave decoder, Metal GPU & BSD/SCNetwork link probing | ScreenCaptureKit, CoreGraphics, CoreMedia, CoreVideo, IOSurface, QuartzCore, Metal, CoreAudio, AudioToolbox, ApplicationServices, IOKit, AppKit, SystemConfiguration |
| `pkg/capture/dxgi`, `pkg/vdd`, `internal/win`, `internal/winsvc`, `internal/winres`, Windows platform I/O (`audio`, `input`, `gamepad`, `clipboard`, `power`, `player/present_windows`, `linkinfo`) | `blood/pkg/capture_win`, `blood/pkg/vdd`, `blood/pkg/win`, `blood/pkg/win_io`; the service runs as `planck-host service` (`blood/cmd/planck_host`), `blood/cmd/planck_service_setup` ports `scripts/service-setup`, and `blood/cmd/planck_winres` ports `scripts/winres` | `std.ffi` | DXGI Desktop Duplication, D3D11/COM wrappers, SudoVDA virtual display IOCTLs, Windows host service & resources, WASAPI audio, SendInput/key-hook, XInput/ViGEm gamepad, Win32 clipboard, power/DPI/link probing, DXGI flip-model presenter | `dxgi.dll`, `d3d11.dll`, `user32`, `advapi32`, `setupapi`, `ole32`, `iphlpapi`, `xinput1_4`, SudoVDA & ViGEm device IOCTLs |
| `pkg/encode`, `pkg/encode/all`, `pkg/encode/encodetest` | `blood/pkg/encode` | `std` | Encoder interface, config, split/sub-frame policy, backend registry | None |
| `pkg/encode/vaapi` | `blood/pkg/encode_vaapi` | `std.ffi` | VA-API HEVC & H.264 (plus AV1) hardware encoder, VPP BGRA->NV12/P010 conversion | `libva`, `libva-drm`, `libdrm` |
| `pkg/encode/nvenc`, `pkg/encode/amf`, `pkg/encode/vpl`, `pkg/encode/vt` | `blood/pkg/encode_nvenc`, `blood/pkg/encode_amf`, `blood/pkg/encode_vpl`, `blood/pkg/encode_vt` | `std.ffi` | NVENC (Linux CUDA + Windows D3D11, split & sub-frame slices), AMD AMF, Intel oneVPL, Apple VideoToolbox | `libnvidia-encode`/`nvEncodeAPI64.dll`, `amfrt64.dll`, `libvpl`, `VideoToolbox.framework` |
| `pkg/decode`, `pkg/decode/linuxdec`, `pkg/decode/internal/hostbuf` | `blood/pkg/decode` | `std` | Decoder interface, pool/finisher contract, Linux VA-API/NVDEC selector | None |
| `pkg/decode/vaapi`, `pkg/decode/nvdec`, `pkg/decode/vt`, `pkg/decode/d3d11` | `blood/pkg/decode_vaapi`, `blood/pkg/decode_nvdec`, `blood/pkg/decode_vt`, `blood/pkg/decode_d3d11` | `std.ffi` | VA-API HEVC/H.264 decode, NVDEC on Linux (tested on a fake driver, not yet on an NVIDIA GPU), Apple VideoToolbox decode, Windows D3D11/Media Foundation decode | `libva`, `libnvcuvid`, `VideoToolbox.framework`, `mfplat.dll` + `d3d11.dll` |
| `pkg/pyrowave`, `pkg/pyrowave/ref` | `blood/pkg/pyrowave`, `blood/pkg/pyrowave_d3d11` (Windows, both ways) | `std.simd` | Wavelet 4:4:4 intra codec: chunk packetizer, bitstream, CPU ref + GPU DWT shaders (Vulkan/Metal/D3D11) | Vulkan compute (Linux), Metal compute (macOS via `darwin_io`), D3D11 compute (Windows) |
| `pkg/audio` | `blood/pkg/audio` | `std.ffi` | 48 kHz stereo PCM pipeline, Opus encode/decode, adaptive jitter buffer, virtual mic routing | `libopus`; Linux PipeWire/PulseAudio; macOS CoreAudio Process Tap/HAL (`darwin_io`); Windows WASAPI (`win_io`) |
| `pkg/input`, `pkg/inputtrace`, `pkg/gamepad`, `internal/linux/{evdev,uinput,portal}` | `blood/pkg/input`, `blood/pkg/inputtrace`, `blood/pkg/gamepad` | `std.json`, `std.sys.Fs` | HID scancodes, held-key tracking, input trace JSONL recorder/reader, gamepad calibration & rumble | Linux `evdev`/`uinput`/XTest/Portal; macOS `CGEvent`/IOHIDManager (`darwin_io`); Windows `SendInput`/XInput/ViGEm (`win_io`) |
| `pkg/clipboard` | `blood/pkg/clipboard` | `std.sys.Fs`, `std.sys.Process` | Bidirectional text/image clipboard sync & loop suppression | Linux Wayland/X11 clipboard (`wl-clipboard`/XCB); macOS `NSPasteboard` (`darwin_io`); Windows Win32 clipboard (`win_io`) |
| `pkg/power` | `blood/pkg/power` | `std.ffi` | Prevent display/system sleep during active streams | Linux D-Bus inhibit; macOS `IOPMAssertion` (`darwin_io`); Windows `SetThreadExecutionState` (`win_io`) |
| `pkg/player` | `blood/pkg/player` | `std.tasks`, `std.sync` | Decoupled decode -> 1-slot mailbox present thread, pacing, HUD overlay stats | Linux Vulkan/EGL DMA-BUF surface; macOS `CAMetalLayer` direct-to-display (`darwin_io`); Windows DXGI flip-model swapchain (`win_io`) |
| `internal/session`, `internal/calibrate` | `blood/pkg/session`, `blood/pkg/calibrate` | `std.tasks`, `std.sync` | Host & client streaming engines for Linux, macOS and Windows, stream switch, resize, audio/mic/input/gamepad/clipboard/file-transfer wiring, route calibration, POSIX & Windows signal shim | Orchestrates platform capture/encode/decode/audio/input/player packages |
| `internal/ui`, `internal/ui/theme`, `assets`, `third_party/mygo` | `blood/pkg/ui_app`, `blood/pkg/assets` | `ui`, `ui.tokens` | Native Planck client GUI (host list, pairing PIN, settings, stats HUD drawer, calibration, hosting switch) replacing MyGo/GTK | `pkg/ui` native GPU backends (AppKit+Metal on macOS, Win32+D3D12 on Windows, Wayland/X11+wgpu on Linux) + native video surface & relative mouse input bridge |
| `cmd/planck-host`, `cmd/planck-client`, `cmd/planck-trace`, `cmd/planck-vdd` | `blood/cmd/planck_host`, `blood/cmd/planck_client`, `blood/cmd/planck_gui`, `blood/cmd/planck_trace`, `blood/cmd/planck_vdd` | `std.sys.Host`, `ui` (`planck_gui` only) | Production host & headless/calibrate client binaries, native GPU desktop GUI binary (`planck_gui`), which also holds the client's command line and ships as `planck-client`, trace analyzer, Windows VDD tool | Entrypoint wiring (`provide { ... }`) |
| `cmd/planck-spike2`, `cmd/spike-mygo-surface`, `cmd/spike-transport` | (Phase 0 dev spikes; not shipped) | — | Replaced by Blood `blood bench` and integration tests | — |

## Fleet-Only CI & Build Verification Policy

All Blood and Go builds, tests, and hardware streaming benchmarks for `ramarivera/planck` run exclusively on our own fleet hardware—never on paid Depot CI, Depot GitHub runners, Depot remote builds, or GitHub-hosted CI/build compute (`ci.yml` and `release.yml` automatic hosted builds are disabled on `ramarivera/planck`; security and code review apps remain active):

- **Linux (`arch-cachy`, `workbench`)**: Workspace `blood check` / `blood lint`, pure VM test suites, native Linux package tests, VA-API cross-machine streaming proofs, and Go `go vet` / `go test` / `go build` checks.
- **macOS (`ramiro-macmini`, `ramiro-macbook`)**: Native macOS `planck_gui` + `ui_app` GPU/headless-smoke tests, live loopback pairing/session tests, Go macOS tests/builds, and Apple Silicon VideoToolbox/ScreenCaptureKit verification.
- **Windows 11 (`zeph`)**: Native `blood.exe` workspace check, Windows package tests (`win`, `capture_win`, `vdd`, `encode_amf`, `encode_vpl`, `decode_d3d11`, `win_io`), Go Windows tests/builds, and live AMF->D3D11 DXVA hardware decode verification.
