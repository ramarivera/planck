# Blood `0.0.22` Gaps — `planck.ui_app` (Desktop Streaming UI)

Tracked toolkit, host-ABI, and workspace gaps encountered while porting Planck's desktop GUI (`internal/ui/**` and `internal/ui/theme/**`) onto Blood `0.0.22`'s native GPU `pkg/ui` (`blood 0.0.22 (#22a8a91f)`).

---

## Capability Summary: What `pkg/ui` (`0.0.22`) Supports Natively vs Requires a Bridge

| Desktop Requirement (Planck) | `pkg/ui` `0.0.22` Status | Exact Source Citation | `planck.ui_app` Integration |
|---|---|---|---|
| **External Linux `Dep { name: "ui", source: .Blood }` native compile/test** | **Direct builds fail** — compiler forces `-fno-gnu-inline-asm` on external C sources while `pkg/ui/linux/ui_linux.h` uses `__asm__` in `UI_LINUX_DEP_LIB` | `compiler/emit/native/compile.blood:16,465,518`, `compiler/emit/native/probe.blood:388,601`, `compiler/emit/native/probe/external.blood:368-371`, `pkg/ui/linux/ui_linux.h:73-75`, `pkg/ui/linux/shell_linux.c:12-19` | `blood check` + `blood lint` + `blood test --engine vm -k "pure:"` pass; use `scripts/build-blood-gui-linux.sh` for native builds and tests |
| GPU-accelerated retained layout, theme tokens, typography, rounded cards, borders, alpha glass, clipping, scroll, text fields, sliders, switches, vector canvas (`ui.View`, `ui.kit`, `ui.tokens`) | **Native** (Metal / D3D12 / wgpu-Vulkan + headless `ui.Window.headless`) | `pkg/ui/view.blood`, `pkg/ui/canvas.blood`, `pkg/ui/kit/*.blood` | Used directly across every view in `blood/pkg/ui_app/` |
| Headless deterministic UI & allocation tests (`ui.FakeShell`, `ui.Window.headless`, `ui.OutlineText`, `ui.Scene`) | **Native with the Linux build script** | `pkg/ui/window/shell.blood`, `pkg/ui/inspect/tape.blood`, `pkg/ui/step.blood` | Native tests exercise scene rendering and warm redraws |
| Native subview slot placement (`View.surface(key, slot_id, w, h)`) | **Native layout placement** (`w.slab.shown.surfaces` / `sh.core.last_surfaces` carry logical `SurfacePlacement`) | `pkg/ui/view.blood`, `pkg/ui/slab/slab.blood:1212`, `pkg/ui/window/core.blood:179` | `stream_overlay.blood` reserves the video slot via `v.surface_styled` |
| Right / Middle / X1 / X2 mouse buttons & horizontal scroll | **Gap (left button + vertical scroll only on all 3 OS hosts)** | `pkg/ui/view.blood` (`MouseButton` doc), `linux/wayland_linux.c:574-586`, `linux/x11_linux.c:1221-1226`, `mac/shell_mac.m:1389-1406`, `win/shell_win.c:1234-1244` | The viewer hooks its own window for the rest: `pointer_win.c`, `pointer_mac.m`, and `scripts/blood-ui-linux-input.patch` with `buttons_linux.h`. They queue with the physical keys in `window_keys.h`. `blood/tests/buttons_*` test each |
| Raw relative mouse / pointer lock & confinement for gaming | **Gap (no lock/confine/warp/relative-delta API in `ui.Window`)** | `pkg/ui/window/shell.blood` (`set_cursor` only) | `WindowBridgeCaps.raw_relative_pointer_lock` + `CursorLockMode` in `backend.blood` |
| Zero-copy external video textures (DMA-BUF / IOSurface / D3D11) | **Partial gap (macOS Metal IOSurface/CVPixelBuffer yes; Win32 CPU-upload only; Linux stubbed `0`)** | `mac/shell_mac.m:3582-3606`, `win/shell_win.c:3386-3397`, `linux/shell_linux.c:2255-2263,2644-2652` | `VideoSurfaceBridge` (`slot_id`, `external_bound`, `frame_width`, `frame_height`) |
| OS file drag-and-drop into window (`UI_CAP_FILE_DROP`) | **Gap (`CapState.Reserved`, unwired in host ABI)** | `pkg/ui/window/caps.blood:26,162,167` | `WindowBridgeCaps.os_file_drop` + `Msg.FileDragEnter` / `Msg.FileDrop` |
| Full system-key interception (`Alt+Tab`, `Cmd+Tab`, Win/Super key) | **Gap (macOS Carbon `CAP_HOTKEYS` registers individual chords only; no full grab/passthrough)** | `pkg/ui/mac/shell_mac.m:4`, `pkg/ui/linux/AGENTS.md` | `WindowBridgeCaps.system_key_capture` + host-side key-hook bridge |
| Linux `ui.desktop` (file dialogs, open URL, notifications, file/PNG clipboard) | **Gap (Linux compiles `desktop_stub.c`, returning `BLOOD_DESKTOP_ERR_UNSUPPORTED`)** | `pkg/ui/desktop/package.blood:22-24`, `pkg/ui/desktop/desktop_stub.c:11-118` | Abstracted behind `UiBackend` (`copy_text`, clipboard, diagnostics) |
| Linux GPU host build deps & Wayland IME / modifier remapping | **Environment & host gap (`wgpu-native` v29 in `/usr/local`, no `text-input-v3`, `Ctrl`->`Cmd` bit 0)** | `pkg/ui/package.blood:27-44`, `pkg/ui/linux/AGENTS.md` | Headless tests run with zero GPU/display libs; live desktop build notes below |
| Per-canvas vector primitive budget (`CTX_STROKES = 256`, `CTX_TRIS = 128`) | **Hard limit** (overflow drops primitives and flags `LayoutRule.CanvasOverflow`) | `pkg/ui/canvas.blood` | `area_chart` draws at most 64 points a line (`charts.blood`). The others have few enough readings by themselves |
| Workspace-root `package.lock` required for any `source: .Blood` member | **Workspace tooling rule** (`pkg_lock_check` looks only at `<ws_root>/package.lock`) | `compiler/drive_core/workspace/discover.blood:279-284,430-440` | Documented in Section 8 below |

---

## 0. Build the Linux GUI with Blood 0.0.22

The stream pointer needs the development files for `xcb-xinput`, `xcb-render` and `wayland-cursor`, plus `wayland-scanner` and `wayland-protocols`. X11 uses RENDER for color cursors. Wayland uses a shared-memory cursor surface and falls back to a themed arrow on compositors without the cursor shape protocol.

Install Clang, the desktop libraries in section 6 and [wgpu-native v29.0.1.1](https://github.com/gfx-rs/wgpu-native/releases/tag/v29.0.1.1). On x86-64 the release archive `wgpu-linux-x86_64-release.zip` has SHA-256 `95a4d90c071005a98d03eab348beaa6b07e16eb00d1dcdb9f8348f75eb97ec5a`. Set `WGPU_PREFIX` to the extracted directory containing `include/webgpu` and `lib/libwgpu_native.so`. Keep that directory installed because the executable loads the shared library there.

```nu
./scripts/build-blood-gui-linux.sh ./planck-gui
./planck-gui -headless-smoke
./scripts/build-blood-gui-linux.sh --test
```

This development build keeps loading `libwgpu_native.so` from `WGPU_PREFIX`. `scripts/bundle-blood-linux.sh` builds the release programs, which contain it. The viewer also holds the command line of `blood/cmd/planck_client`, so `-headless`, `-calibrate` and `-reset` work in it.

The script verifies the locked dependencies, copies them to a temporary workspace, and uses Clang library pragmas for the Linux UI. It leaves the dependency store unchanged. Native tests also need Blood's `pkg/verify`. Set `BLOOD_SOURCE` to an existing Blood checkout with the locked commit or the script fetches that commit for the test. The direct external build still fails as shown below.

### Observed Failure (Live Reproduction on `x86_64-pc-linux-gnu`, `blood 0.0.22`, `clang 23.1.5`)

Running `blood test --release blood/pkg/ui_app/` or `blood test --dev blood/pkg/ui_app/` passes type-checking (`ok: check`) and lint (`ok: 0 lint findings`), then fails during native C emission of Blood's own official `ui` package (`linux/shell_linux.c`):

```text
[lower] rejected emit: cc exit 1: .blood/pkgs/<hash>/linux/shell_linux.c:12:1:
  error: GNU-style inline assembly is disabled
   12 | UI_LINUX_DEP_LIB("wayland-client");
      | ^
.blood/pkgs/<hash>/linux/ui_linux.h:75:6: note: expanded from macro 'UI_LINUX_DEP_LIB'
   75 |      __asm__(".section .deplibs,\"MS\",%0x6fff4c04,1\n.asciz \"" lib "\"\n.previous")
      |      ^
```

### Root Cause in Blood `0.0.22`

1. **External native C compile sandbox** (`compiler/emit/native/compile.blood:16,19,465,518`, `compiler/emit/native/probe.blood:388,600-601`):
   ```blood
   priv const NATIVE_EXTERNAL_NO_ASM_FLAGS: [str; 3] = [
       "-fno-gnu-inline-asm", "-fno-asm-blocks", "-fno-autolink"
   ]
   ```
   Blood unconditionally appends `-fno-gnu-inline-asm` to every C source compiled for an external dependency (`s.external == true`), and `compiler/emit/native/probe/external.blood:368-371` rejects any manifest flag attempting to re-enable `-fgnu-inline-asm`.
2. **Official `pkg/ui` Linux C sources rely on GNU inline `__asm__`** (`pkg/ui/linux/ui_linux.h:73-75`):
   ```c
   #if defined(__ELF__) && (defined(__clang__) || defined(__GNUC__))
   #  define UI_LINUX_DEP_LIB(lib) \
        __asm__(".section .deplibs,\"MS\",%0x6fff4c04,1\n.asciz \"" lib "\"\n.previous")
   #endif
   ```
   This macro is expanded across `shell_linux.c:12-19`, `wayland_linux.c:8`, `x11_linux.c:7,9`, `wgpu_linux.c:30,2175-2177`, `text_linux.c:11-13`, `a11y_linux.c:10`, and `protocols_linux.c:6`.
3. **Why Blood's own monorepo tests do not catch this**: inside the `blood` repo, `pkg/ui` is an internal workspace package (`s.external == false`), so `native_with_external_no_asm` is a no-op (`native_probe_tests.blood:1396`). Any external Linux project following `docs/guide/ui.md:45` and `pkg/ui/README.md:59` (`Dep { name: "ui", source: .Blood, allow_ffi: true, allow_callbacks: ["blood_ui_live_relayout_cb"] }`) sets `s.external = true` and fails immediately on `clang`. (macOS and Windows do not compile `linux/*.c`.)

### Minimal Reproducer

```blood
// package.blood in any external Linux repo:
Package {
    name: "repro.ui_linux"
    deps: [
        Dep {
            name: "ui"
            source: .Blood
            allow_ffi: true
            allow_callbacks: ["blood_ui_live_relayout_cb"]
        }
    ]
}
// Any native `blood build` or `blood test --release` fails at shell_linux.c:12 with:
//   error: GNU-style inline assembly is disabled
```

### Upstream Fix Needed in Blood

Replace the `__asm__(".section .deplibs,...")` macro in `pkg/ui/linux/ui_linux.h` with a mechanism compatible with `-fno-gnu-inline-asm` (for example, `#pragma comment(lib, ...)` with a safe allowlist or compiler-driven optional library probing from `pkg/ui/package.blood`'s `optional=<lib>` list rather than inline assembly in C sources).

---

## 1. Secondary Mouse Buttons (`Right`, `Middle`, `X1`/`X2`) and Horizontal Scroll Not Forwarded

### Evidence in Blood `0.0.22`

`ui.MouseButton` declares `Left`, `Right`, and `Middle`, and `pkg/ui/view.blood` notes:
> *"Desktop hosts currently emit `Left`; `Right` and `Middle` are forwarded when encoded on the host wire."*

In the native C/ObjC host shells, `HostEvent` (`EV_DOWN` / `EV_UP`) carries only `(x, y, mods, t_ns)` with no button discriminant, and non-left buttons are dropped at the OS callback:

- **Linux Wayland (`pkg/ui/linux/wayland_linux.c:571-586`)**:
  - `ptr_button` checks `if (button == 0x110u)` (`BTN_LEFT` only); `BTN_RIGHT` (`0x111`), `BTN_MIDDLE` (`0x112`), and side buttons (`0x113`/`0x114`) are ignored.
  - `ptr_axis` checks `if (axis != WL_POINTER_AXIS_VERTICAL_SCROLL) return;`, dropping horizontal scroll.
- **Linux X11 (`pkg/ui/linux/x11_linux.c:1218-1227`)**:
  - `XCB_BUTTON_PRESS` / `XCB_BUTTON_RELEASE` only forwards `bp->detail == 1` (left) and `4`/`5` (vertical wheel); buttons `2` (middle), `3` (right), `6`/`7` (horizontal wheel), and `8`/`9` (back/forward) are ignored.
- **macOS (`pkg/ui/mac/shell_mac.m:1389-1406`)**:
  - Only `mouseDown:` / `mouseUp:` are wired to `EV_DOWN`/`EV_UP`; `rightMouseDown:` and `otherMouseDown:` are absent.
- **Windows (`pkg/ui/win/shell_win.c:1234-1244`)**:
  - Only `WM_LBUTTONDOWN` / `WM_LBUTTONUP` emit `EV_DOWN`/`EV_UP`.

### Minimal Reproducer

```blood
// In any pkg/ui scene, Input.Down / Input.Up carries no MouseButton field on the host wire,
// and HostEvent has no button tag:
//   ui.Input.Down { x: f32, y: f32, mods: u8 }
// Secondary clicks on a streaming viewport cannot be distinguished inside ui.View callbacks
// without either extending HostEvent in pkg/ui or routing pointer events through a native input bridge.
```

### Bridge Design in `planck.ui_app`

- `WindowBridgeCaps.secondary_mouse_buttons: bool` (`blood/pkg/ui_app/backend.blood`) advertises whether the runtime shell installs a native pointer-capture bridge over the video surface (`planck_client` attaches it to the surface HWND / NSView / wl_surface when streaming).
- All Planck chrome interactions (hosts, pairing, settings, calibration, stream menu, HUD) work cleanly with left click + keyboard navigation + `ui.View` callbacks alone.

---

## 2. No Raw Relative Pointer Lock / Confinement / Pointer Warp

### Evidence in Blood `0.0.22`

Planck's remote desktop / gaming client requires locked relative pointer deltas (`CursorLockMode`: confined/hidden cursor + raw unaccelerated `dx, dy` counts via Wayland `zwp_pointer_constraints_v1` + `zwp_relative_pointer_v1`, X11 `XI_RawMotion` + `XGrabPointer`, macOS `CGAssociateMouseAndMouseCursorPosition`, or Win32 `WM_INPUT` + `ClipCursor`).

Blood `0.0.22` `pkg/ui/window/shell.blood` exposes `Window.set_cursor(PointerCursor)` (cursor shape only: `Arrow`, `Pointer`, `Text`, `ResizeEw`, `ResizeNs`, `Grab`, `Grabbing`) and `set_ignores_mouse(bool)` (for pass-through overlay panels), with no pointer lock, cursor hide/warp, or raw relative motion event variant.

### Minimal Reproducer

```blood
// ui.Window provides cursor styling only:
//   sh.set_cursor(ui.PointerCursor.Arrow)
// There is no sh.lock_pointer(...) / sh.set_cursor_visible(false) or Input.RawMouseDelta { dx, dy }.
```

### Bridge Design in `planck.ui_app`

- `CursorLockMode` (`Released`, `Confined`, `RelativeRaw`) and `WindowBridgeCaps.raw_relative_pointer_lock` live in `blood/pkg/ui_app/backend.blood`.
- `DesktopBridgeState.cursor_lock` and `Msg.ToggleCursorLock` let `planck.ui_app` drive lock/unlock transitions from the stream menu, hotkey (`Ctrl+Alt+G`), and cursor-lock pill indicator while delegating OS pointer capture to the client runtime shell.

---

## 3. External Zero-Copy Video Texture Embed (Linux Stubbed, Windows CPU-Upload Only)

### Evidence in Blood `0.0.22`

Blood `0.0.22` provides two distinct mechanisms for embedding video:
1. **`View.surface(key, slot_id, w, h)`** (`pkg/ui/view.blood`, `pkg/ui/window/surface.blood`): layout-resolved native subview slot (`Scene.surface(slot_id)` returns the logical `Rect` so a host can position a native child surface behind or inside the window).
2. **`ui.ImageId.external(slot)` / `UI_CAP_EXTERNAL_TEX`**:
   - **macOS (`pkg/ui/mac/shell_mac.m:3582-3606`)**: `blood_mac_set_external_texture` supports direct Metal `IOSurface` / `CVPixelBuffer` / `MTLTexture` binding plus `blood_ui_upload_external_pixels`.
   - **Windows (`pkg/ui/win/shell_win.c:3386-3397`)**: implements `blood_ui_upload_external_pixels` (CPU copy to D3D12 texture), with no `DXGI` shared handle / D3D11 zero-copy import entry point.
   - **Linux (`pkg/ui/linux/shell_linux.c:2255-2263, 2644-2652`)**: `blood_ui_upload_external_pixels`, `blood_ui_clear_external_texture`, and `blood_ui_gpu_fence` are all stubbed returning `0u` with the explicit comment `// This backend has no external texture leases`. There is no VA-API / DMA-BUF / Vulkan external memory import path in `wgpu_linux.c`.

### Minimal Reproducer

```blood
// On Linux, querying a live Window's capability mask shows UI_CAP_EXTERNAL_TEX == 0,
// and calling blood_ui_upload_external_pixels / blood_ui_clear_external_texture returns 0 (no-op).
// By contrast, View.surface("video_surface", slot_id, .Fill, .Fill) resolves cleanly on every host
// and in headless scenes via scene.surface(slot_id).
```

### Bridge Design in `planck.ui_app`

- `VideoSurfaceBridge` (`blood/pkg/ui_app/backend.blood`) carries `slot_id: u32` (always laid out via `v.surface_styled("video_surface", s.bridge.video.slot_id, .Fill, .Fill, surf_st)` in `stream_overlay.blood`), `external_bound: bool`, and `frame_width`/`frame_height`.
- On macOS, the runtime can bind a decoded `IOSurface`/`CVPixelBuffer` directly to `slot_id` (`blood_mac_set_external_texture`) or host a `CAMetalLayer` at `scene.surface(slot_id)`; on Linux/Windows, the runtime attaches a VA-API/Vulkan or D3D11/DXGI child swapchain to the resolved `scene.surface(slot_id)` rect, while Planck's floating button, stream menu, metrics HUD, file-drop overlay, and toasts composite directly above it in `pkg/ui`.

---

## 4. OS File Drag-and-Drop (`UI_CAP_FILE_DROP`) Is Reserved / Unwired

### Evidence in Blood `0.0.22`

`pkg/ui/window/caps.blood:26,162,167` defines `UI_CAP_FILE_DROP` (bit 17), but explicitly marks it `CapState.Reserved`:
> *"Reserved — not yet wired into host ABI; hosts must not advertise it."*

No OS drag-enter, drag-leave, or dropped-file-path event is emitted by `shell_linux.c`, `shell_mac.m`, or `shell_win.c`.

### Bridge Design in `planck.ui_app`

- `WindowBridgeCaps.os_file_drop: bool` reflects whether the embedding shell hooks `wl_data_device` / `Xdnd` / `NSDraggingDestination` / `WM_DROPFILES`.
- `planck.ui_app` implements the complete MVU drag-overlay and transfer-pill state machine (`Msg.FileDragEnter`, `Msg.FileDragLeave`, `Msg.FileDrop`, `Msg.CancelFileTransfer`, `Msg.DismissFileTransfer`) in `file_transfer.blood`, verified end-to-end in headless tests.

---

## 5. System-Key Interception & Linux `ui.desktop` Stubs

### Evidence in Blood `0.0.22`

1. **System-key passthrough (`Alt+Tab`, `Cmd+Tab`, Super/Win)**: `pkg/ui/mac/shell_mac.m:4` only provides Carbon per-chord global hotkeys (`UI_EV_HOTKEY`); neither Linux nor Windows exposes full OS system-key grab/passthrough for remote-desktop sessions. Additionally, `pkg/ui/linux/AGENTS.md` documents that Linux remaps `Ctrl` -> `Cmd` (modifier bit 0) and `Super` -> `Ctrl` (bit 3) for cross-platform UI shortcuts, which a remote-desktop input bridge must bypass when forwarding physical scancodes.
2. **`ui.desktop` on Linux**: `pkg/ui/desktop/package.blood:22-24` compiles `desktop_stub.c` on Linux, returning `BLOOD_DESKTOP_ERR_UNSUPPORTED` for file pickers, notifications, URL opening, and file/PNG clipboard operations.

### Bridge Design in `planck.ui_app`

- `hotkeys.blood` keeps Go's action names, defaults and refusals, and `client.json` stores the same chords (`Ctrl+Alt+Shift+Super+K`).
- Stop Hosting and Kick Client are registered with the desktop while hosting. The toolkit does this on macOS and Windows but stubs it on Linux, so `scripts/blood-ui-linux-input.patch` adds X11 key grabs (`hotkeys_linux.h`) and the GlobalShortcuts portal for Wayland (`hotkey_portal_linux.c`).
- Immersive mode sends Alt+Tab, the Windows key, Cmd+Tab and the like to the host, as `cmd/planck-client/syskeys*.go` does. `syskeys.h` holds the decision that the Windows hook (`syskeys_win.h`) and the macOS event tap (`syskeys_mac.h`) share. Linux (`syskeys_linux.h`) uses the compositor's shortcuts inhibitor on Wayland and a keyboard grab on X11. If the viewer's window loop stops for a second, the keyboard goes back to the desktop.
- Clipboard copy (`copy_text`) and native desktop operations are routed through `trait UiBackend` so Linux builds can bind XDG portals / `wl-clipboard` / `xclip` without depending on `ui.desktop`.

---

## 6. Linux Native GPU Build Dependencies (`wgpu-native` v29) & Wayland IME

### Evidence in Blood `0.0.22`

- `pkg/ui/package.blood:27-44` links optional Linux libraries (`wayland-client`, `xkbcommon`, `xcb`, `xcb-randr`, `wgpu_native`, `harfbuzz`, `fontconfig`, `freetype`, `dbus-1`) via ELF `.deplibs` (`UI_LINUX_DEP_LIB`) only when headers are present (`__has_include`).
- `pkg/ui/linux/AGENTS.md` documents that building a live Linux GPU window requires `wgpu-native` v29 installed in `/usr/local/include/webgpu` and `/usr/local/lib/libwgpu_native.so`, Clang 19+, and a Vulkan driver, and notes that Wayland `zwp_text_input_v3` (IME) is not yet implemented.
- Headless tests (`ui.Window.headless(.Dark)` + `ui.OutlineText {}`) require none of these runtime windowing/Vulkan services and never open a window or steal focus.

---

## 7. Per-Canvas Primitive Limit (`CTX_STROKES = 256`, `CTX_TRIS = 128`)

### Evidence in Blood `0.0.22`

`pkg/ui/canvas.blood` caps each `View.canvas` / `View.canvas_static` call at `CTX_STROKES = 256` stroke segments and `CTX_TRIS = 128` triangles; exceeding either increments `Rec.dropped` and triggers `LayoutRule.CanvasOverflow`.

### Mitigation in `planck.ui_app`

- `area_chart` (`blood/pkg/ui_app/charts.blood`) reduces its series, such as an hour of latency, to at most 64 points a line before it draws. Statistics uses it for latency and bitrate.
- The metrics window's small stage lines (`stage_spark`) and the frame pacing bars (`frame_pacing.blood`) don't share that limit. They draw a fixed, short stretch of readings.

---

## 8. Workspace `package.lock` Requirement for `source: .Blood` Dependencies

### Evidence in Blood `0.0.22`

In `compiler/drive_core/workspace/discover.blood:279-284,430-440`, `pkg_found_checked` resolves `package.lock` exclusively at the workspace root (`join_root_rel(clean, "package.lock")`). Whenever any workspace member declares an external `Dep { source: .Blood }` (such as `planck.ui_app` depending on `ui` and `ui.tokens`), `blood check` / `blood test` / `blood lint` requires a workspace-root `package.lock` generated by `blood pkg lock` and populated with `blood pkg fetch` (otherwise failing with `error: package.lock: external dependency needs blood pkg lock`).

---

## 9. Layout and Focus Limits Found While Matching Go's Look

| Limit in `0.0.22` | What the port does |
|---|---|
| A `Row` doesn't wrap. `ui.Box` has no such option (`slab/slab.blood:551`), and what doesn't fit is cut off | `chip_flow` (`chips.blood`) measures and breaks lines. Elsewhere grids with a fixed number of columns, or drop-downs |
| Text wraps or is clipped. There is no ellipsis | Names get a line of their own, or a length limit |
| An `overlay` is on top of everything, but a scroll view still clips it | Flyouts and drop-downs are drawn outside the scrolled page, at a place measured after the frame (`stream_menu_layout`, `metrics_layout`, `pick_layout`). `-demo` doesn't measure, so they stay hidden there |
| Moving the focus doesn't scroll to it | Long lists draw their own window of entries (`dropdown.blood`) |
| A box at opacity 0 can't be clicked or focused | Hidden controls that must stay reachable keep a trace of opacity |
| `ui.engine.Role` has no slider, and no choice in a list (`a11y.blood`) | A slider is announced as a button with its value. `describe_choice` says which setting a choice belongs to |
| `UI_CAP_REDUCE_MOTION` is reserved and never set on desktop (`window/caps.blood`) | None yet (planck-ymt) |

---

## 10. Verification Matrix (`blood 0.0.22`)

Run after `blood pkg lock && blood pkg fetch`.

| Platform / Command | Result | Notes |
|---|---|---|
| Linux: `blood check` and `blood lint` on `blood/pkg/ui_app/` and `blood/cmd/planck_gui/` | **PASS** | Run on every change |
| Linux: `blood test --engine vm blood/pkg/ui_app/` | **Partly refused** (`host effects require native execution`) | Tests that draw a scene need native code. Use the script below |
| Linux: `scripts/build-blood-gui-linux.sh --test` | **PASS** at c100e209, 695 of 695 | Session, GUI, UI and power tests with the locked toolkit. Another 385 tests of the other packages pass too |
| macOS on Apple silicon: `blood test --release blood/pkg/ui_app/ blood/cmd/planck_gui/` | **PASS** at 37834cd3, 389 of 389 | A commit of #160, without a window. Nothing newer has run there |
| Windows 11: the same tests with `blood.exe` | **PASS** at c100e209 | Without a window, within 793 of 793 across the packages tested there. All three programs build |

### Native Desktop Binary Isolation (`blood/cmd/planck_gui/`)

The native GUI runs `LiveApp` by default. Use `-config <dir>` to select a separate directory for settings, identities and trust stores. Without it, Planck uses `planck.config.dir()`. Both `-demo` and `-headless-smoke` use the demo app and leave the live configuration alone. Only `blood/pkg/ui_app` and `blood/cmd/planck_gui` depend on Blood's `ui` package.

Blood's `UiBackend` trait is pure. The live window calls `update_with` and dispatches the resulting request before routing the next event. Refresh queries the local Tailscale daemon and probes LAN and online tailnet addresses, each with a 250 ms budget. Accepting connections and calibrating run in separate cancellable tasks. While hosting, a new host name, file transfer, clipboard, stay awake, lock, mute, privacy mode and the idle limit reach the running host, and its client stays connected. The encoder GPU waits for the next start. "Rotate PIN" gives the running host a new code without a restart. Any other host setting restarts the listener, which disconnects the client, as in Go. Rotating a fixed PIN replaces it in `host.json`. A rotated one-time PIN is removed from that file before the listener starts and the session service handles subsequent rotations.

Pairing verifies the advertised certificate during a real control and media handshake. Tailnet trust also requires a fresh same-user WhoIs result. The host still decides whether it already trusts this client. When it refuses, the GUI offers PIN pairing. The client stores a pin only after successful authentication.

Connect and Quick Connect keep a pinned session open in the native window. The client decodes on VA-API, NVDEC, VideoToolbox or D3D11 and shows the decoder's own surface under the toolkit's window. NVDEC copies its pictures into memory the compositor shares. Where neither works, an RGBA image goes to the toolkit through CPU memory, and the diagnostics say why. Headless checks and pairing still use short network probes. HDR10 is shown on macOS, on a display that has it, as in Go. Go shows it nowhere else.

### macOS QUIC dependencies

Check `otool -L /opt/homebrew/lib/libngtcp2_crypto_ossl.dylib` before building. The OpenSSL major version in that output must match the one linked by the GUI. Mixing OpenSSL 3 and 4 can crash the first dial. For installations where the unversioned Homebrew links point at a different version, the QUIC package searches two optional directories first. For example, when ngtcp2 uses OpenSSL 4, create these links if absent.

```nu
ln -s /opt/homebrew/opt/openssl@4/include /opt/homebrew/include/planck-openssl
ln -s /opt/homebrew/opt/openssl@4/lib /opt/homebrew/lib/planck-openssl
```

Check `otool -L ./gui_cli` after building. Both libssl and libcrypto should resolve to the matching major version. The native GUI loopback test exercises discovery, PIN rejection, pairing, reconnect, calibration and listener shutdown without opening a window.
