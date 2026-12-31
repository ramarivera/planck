# Changelog

Each release has a section `## [X.Y.Z]`. The Release workflow publishes that section as the release notes and stops when it is missing. Write what a user can do now, one line per change, and name breaking changes first.

## [Unreleased]

- The release workflow now packages Blood for all seven artifacts, including Intel Mac DMGs cross-compiled on Apple silicon. On Intel Macs, `scripts/install-macos.sh` installs a verified Apple-silicon-built Blood bundle (`--bundle`, `PLANCK_APP_BUNDLE`, or staged under `dist/blood/` or `dist/`) instead of silently falling back to Go, while preserving explicit Go opt-in (`--go` or `make install-go`).
- The platform installers and release workflow now use Blood on Linux, Apple silicon and Windows x64.
- Mac hosts measure latency from frame delivery when the display timestamp is missing, in the future or at least a second old.
- On macOS, launch Planck.app with `-host` to host without a window under the app's Screen Recording permission.
- macOS local installs preserve the Developer ID signatures that macOS uses to recognize the app and host across updates.
- Blood port: Linux tarball (x86_64) and macOS disk image (Apple silicon) with installers, under the same names and paths as the Go build.
- Windows: install for all users with the optional Planck Host service enabled by default for UAC and elevated apps. Choose the EXE for per-user setup, the MSI for managed deployment, or the portable zip.
- Blood port: Windows hosts stream from NVIDIA GPUs with NVENC, in HEVC (also 10-bit and 4:4:4), AV1 (also 10-bit) and H.264. A picture's first slice leaves while the rest still encodes, and a lost frame no longer costs a keyframe.
- Blood port: Windows hosts with an AMD GPU also stream H.264 and AV1, and Linux hosts can use NVENC (not yet tried on an NVIDIA GPU).
- Blood port: a display that changes its resolution, sleeps or disappears no longer disconnects the client.
- Blood port: a display plugged in while the host runs is offered to the next client, and one that was unplugged no longer is.
- Blood port: a Windows host started with `-vdd on` streams the physical display when it can't make a virtual one, and says so. Privacy mode still refuses.
- Blood port: Windows hosts with an Intel GPU stream HEVC through oneVPL (not yet tried on an Intel GPU).
- Blood port: Windows hosts stream PyroWave from any Direct3D 11 GPU.
- Blood port: Windows hosts and viewers no longer handle most pictures up to 14 ms late, and a host's stats line no longer holds up a picture every two seconds.
- Blood port: Windows hosts stream every change of the display, as the Go build does, and no longer slow the desktop down by copying each picture.
- Blood port: the stream follows when a Windows host's desktop goes into HDR or out of it.
- Blood port: Enter works in Quick Connect, when renaming a host and in the PIN field, and every settings page opens at its top.
- Blood port: a computer can stop answering LAN discovery while it hosts (Settings, Network), metrics can start compact or full, and shortcuts on a Mac show as ⌃⌥O.
- Blood port: the Audio page says where a client's microphone plays on this computer, and the General page where the input trace is written.
- Blood port: in full screen, a game that hides the cursor without capturing the mouse turns its camera without stopping at the screen's edge. Locking the mouse on a desktop keeps the cursor visible and on the picture. Coming back to the stream waits for a click before it locks the mouse again.
- Blood port: errors from audio, the clipboard, controllers, the network and the graphics card read as sentences on screen and in the log, and `planck-host -synth` takes the codec, frame rate and bitrate the client picks unless `-codec`, `-fps` or `-bitrate` name them.
- Blood port: `-no-tailscale` makes the app, `planck-client` and `planck-host` leave this machine's Tailscale alone: they ask it nothing and send nothing to its addresses.
- Blood port: Auto-tune's result shows what the Go build's does: the gain and what it measures, the whole route, and each candidate's network time, bitrate, bad frames and score. On Windows it no longer reports packet loss that isn't there.
- Blood port: the main window has a smallest size, Settings shows this computer's name, each GPU is one choice beside Automatic and can be measured again on Windows, and a screen reader hears which setting a choice belongs to.
- Blood port: on Windows the stream's own window opens sooner after a click on Connect, because the app keeps one ready while it is idle.
- Blood port: on a Windows PC with an AMD GPU, a click on Connect right after the start could freeze or close the app, because AMD's driver crashes when a window is made while its encoder is being opened. The app now keeps the two apart, and the window opens sooner after such a click.
- Blood port: on a Windows PC with an AMD GPU, the app could also crash when a stream's picture first showed or its window was resized while the app checked the encoders, which it does every few seconds while Settings is open. Both now wait for the check to be done with AMD's encoder.
- Blood port: on Windows the app's window shows sooner after the start. The first windows are drawn by the processor and move to the graphics card as soon as its driver is ready. They keep their last picture until it has drawn the next one.
- Blood port: on Windows a stream keeps playing while its window or the main window is dragged to another size, and both windows keep drawing. Until now the picture froze until the mouse button was up. On Linux with X11, sound and input no longer wait for the window either.
- Blood port: on macOS and Linux with Wayland a stream keeps playing while its window is moved, resized or held, too. On a Mac, entering and leaving full screen no longer stops the picture for up to 0.6 seconds.
- Blood port: the app takes 10-bit HEVC and AV1 streams on Windows.
- Blood port: 10-bit streams have the right colours on KDE with Wayland. They were far too strong, because KDE took them for HDR.
- Blood port: on Windows the viewer shows each picture sooner. It no longer copies every picture on the GPU, only to have it when the window changes size.
- Blood port: on Windows, coloured edges in a stream look the same on every GPU. Some drivers moved the colour by up to a row of pixels.
- Blood port: hosts with an NVIDIA GPU stream the desktop's colours as they are. Saturated ones used to come out slightly off, as with the Go build.
- Blood port: messages over the stream go away by themselves, and hiding the overlay hides the metrics too.
- Blood port: a host takes in mouse, keyboard and gamepad input at once, also while it waits for the display or encodes a picture. On Windows that wait was about 8 ms on a still desktop.
- Blood port: a host opens the sound beside the stream, so a sound server that is slow or doesn't answer no longer delays the picture and the mouse.
- Blood port: the mouse and keyboard work as soon as a stream starts, not only once the host's capture and encoder are open, which took up to a second.
- Blood port: on a Windows host the mouse goes on hitting the right place after a display is added, moved or unplugged during a stream, and a key or button held meanwhile stays held.
- Blood port: a host opens its control port again when it stops working, raises an AMD GPU's clocks on Linux while it streams (where the user may), says which port another app is using, and logs who connects and leaves.
- Blood port: a graphics driver that hangs no longer locks everyone out of a host. After five seconds the host says so in its log and takes the next client.
- Blood port: a sound server that never answers no longer locks everyone out of a host either.
- Blood port: the mouse and keyboard no longer stall while a host writes a received file to its disk, however slow that is.
- Blood port: a host that was killed while it received a file removes what is left of that file when it starts again.
- Blood port: a host says why it can't move the mouse or type, which client it turned away and why, and when its picture stops during a stream.
- Blood port: the headless client's report has the same lines as the Go build's, and the round trip no longer starts out seconds too high.
- Blood port: `planck-host` shares the clipboard both ways unless `host.json` or `-clipboard` says otherwise, as the Go build does. Its log names the encoders, the route, what a client and the host agreed on, and what holds the GPU's clocks up, and a client that is turned away reads why.
- Blood port: changing the host name, file transfers, the clipboard, stay awake, lock, mute, privacy mode or the idle limit while hosting, or rotating the PIN, no longer disconnects the device that is streaming.
- Blood port: Settings sets a bitrate up to 1000 Mbps, leaves out apps that aren't running by name, and shows every left-out app and never-sent key when there are many.
- Blood port: on Windows, a mouse that reports places instead of motion turns a game's camera too, as in a virtual machine, over a remote desktop or on some pen tablets, and by as many pixels as it moved.
- Blood port: `planck-client -calibrate` prints the same report as the Go build: the receive queue, a table of every candidate, the display settings it tried and the routes a reset covered. `-json` prints one value a line.
- Blood port: the mouse and keyboard no longer stall while a host switches to another display, changes the size of a virtual one or makes it.
- Blood port: any display of the host can be picked while streaming, also one that needs another codec, sits on another GPU or has no HDR. A virtual display follows the viewer's window to a screen with another refresh rate or scale.
- Blood port: Settings lists the encoder GPUs with what each measured, tells displays apart by number, size and refresh rate, can follow the primary display again, and puts the device that paired last first.
- Blood port: a host's own video settings say what Auto follows and which values are its own, and Settings names the codec that streams now and every route Auto-tune has tuned.
- Blood port: the pairing panel takes the code in its six cells, says by which route it reaches the host and what a different fingerprint means, and a host shows its whole fingerprint to compare.
- Blood port: where the system asks for less motion, the stream button and messages neither slide nor fade. Dropping files says where they go, or that a transfer is still running.
- Blood port: Linux hosts and viewers can share text and images again, including when started with `-no-tailscale`.
- Blood port: what you copy while a viewer reconnects still reaches it, for ten seconds and for that viewer alone. The logs of the host and the viewer say why a clipboard isn't shared.
- Blood port: a Linux host no longer encodes more pictures a second than its X11 display shows when an older client asks for more, so each picture gets its full share of the bitrate.
- Blood port: a viewer whose decoder can't keep up skips pictures instead of falling seconds behind.
- Blood port: a lost picture no longer costs the viewer's host a keyframe where it can do without, and the figures of lost and dropped pictures start again when the stream or its route changes.
- Blood port: Auto-tune shows the percentage and marks where a run stopped. Statistics shows the capture display and encoder while hosting and the display phase and refresh rate while streaming.
- Blood port: the app and `planck-client` say in their log which route a stream takes, when it stalls, moves or ends, and when the decoder or the sound fails. Sound that failed is tried again after 250 ms.
- Blood port: a Windows host starts its encoder again when an Intel GPU hangs over a picture for two seconds, instead of sending an empty one.
- Blood port: a host sends its last picture again, up to five more times if the viewer hasn't confirmed it. Before, one lost just as the desktop came to rest stayed missing until something moved.
- Blood port: a viewer whose first keyframe is lost asks for another even if nothing else comes. Before, it could stay black until something moved.
- Blood port: a sound server that answers slowly or never no longer holds up a host's input when the client's microphone is on or the speakers are muted.

## [0.2.1]

- Mouse capture and cursor-jumping fixes: fixed macOS pointer warp handling so synthetic warps are distinguished from real mouse motion and queued events by timestamp, prevented warps from leaking into relative motion or stale UI events, and tightened hidden-cursor warp detection on the host so games that repeatedly re-center the pointer stay locked smoothly.
- Input-area and multi-display fixes: kept the host input area aligned with the captured display's current mode and picture size, and clamped cursor releases off the streamed display to the nearest edge on it.
- Synchronized input and cursor trace mode: bounded, asynchronous JSONL diagnostics tracing across client and host (`Settings › General › Diagnostics`, `-input-trace`, or `PLANCK_INPUT_TRACE=1`) for troubleshooting pointer lock, cursor state, and relative-motion issues, with zero overhead when disabled.

## [0.2.0]

- Breaking: default ports are now UDP 41000 (discovery), 41001 (QUIC control) and 41002 (media). The old 47700-47702 fall in the range WSL's mirrored networking reserves on Windows, where the host could not start. A `host.json` that still holds the old defaults moves to the new ones; custom ports stay. Update host and client together: older clients listen for hosts on 47700.
- Linux desktop client and host (beta): full desktop `planck-client` GUI and standalone `planck-host` with X11 MIT-SHM and Wayland ScreenCast/PipeWire capture, NVIDIA NVENC and VA-API HEVC encode, audio, input, `.desktop` entry, `planck-host.service`, and `install.sh` (x86_64 and aarch64 tarballs). Newly shipped and CI-tested — Linux hardware feedback is welcome.
- Auto-tune: in-app auto-configurator that benchmarks codec, slice count, VSync and bitrate for each host.
- VSync phase-locking (`-phase-lock`) to align frame presentation with the display's scan-out grid and cut pacing jitter.
- Windows UDP GSO send batching and macOS receive-queue pacing for smoother high-bitrate bursts on LAN.
- Discovery and recovery fixes: a host on a custom discovery port also announces on the default port, and a lost frame reported while waiting for the display recovers on the next picture via reference invalidation instead of falling back to a keyframe a frame later.
- Single desktop download per platform runs both client and built-in host (via the in-app Hosting toggle), with standalone `planck-host` included for headless or background-service hosting.

## [0.1.0]

The first public release.

- Stream a desktop or a game from a Windows or macOS host to a Windows or macOS client, with hardware encode on NVIDIA (NVENC), AMD (AMF), Intel (oneVPL) and Apple (VideoToolbox) GPUs.
- HEVC, AV1 and H.264, with 4:4:4 chroma and 10-bit HDR10 where the GPU supports them.
- Encrypted low-latency UDP media with adaptive error correction and rate control.
- Find and pair hosts on the local network and on Tailscale; same-user Tailscale devices pair without a PIN.
- Audio, microphone, gamepads, keyboard, mouse and clipboard.
- Windows installer (no administrator rights needed) and portable zip, macOS DMGs for Apple silicon and Intel, and a Linux command-line preview.
- Anonymous usage telemetry through TelemetryDeck: install, launch and stream counts with the codec and route type, under a hashed random ID, and never names, addresses, screen content, audio, input or PINs. It is on by default; turn it off in Settings › General, or with `planck-host -no-telemetry`. See [Privacy](README.md#privacy-anonymous-usage-telemetry).
