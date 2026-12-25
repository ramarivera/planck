# Blood `0.0.22` Gaps — `planck.ui_app` (Desktop Streaming UI)

Tracked toolkit, host-ABI, and workspace gaps encountered while porting Planck's desktop GUI (`internal/ui/**` and `internal/ui/theme/**`) onto Blood `0.0.22`'s native GPU `pkg/ui` (`blood 0.0.22 (#22a8a91f)`).

---

## Capability Summary: What `pkg/ui` (`0.0.22`) Supports Natively vs Requires a Bridge

| Desktop Requirement (Planck) | `pkg/ui` `0.0.22` Status | Exact Source Citation | `planck.ui_app` Integration |
|---|---|---|---|
| GPU-accelerated retained layout, theme tokens, typography, rounded cards, borders, alpha glass, clipping, scroll, text fields, sliders, switches, vector canvas (`ui.View`, `ui.kit`, `ui.tokens`) | **Native** (Metal / D3D12 / wgpu-Vulkan + headless `ui.Window.headless`) | `pkg/ui/view.blood`, `pkg/ui/canvas.blood`, `pkg/ui/kit/*.blood` | Used directly across every view in `blood/pkg/ui_app/` |
| Headless deterministic UI & allocation tests (`ui.Window.headless`, `ui.OutlineText`, `ui.Scene`) | **Native** (zero GUI window / no focus steal) | `pkg/ui/window/shell.blood`, `pkg/ui/step.blood` | Exercised in `blood/pkg/ui_app/ui_app_tests.blood` |
| Native subview slot placement (`View.surface(key, slot_id, w, h)`) | **Native layout placement** (`Scene.surface(slot_id)` returns logical `Rect`) | `pkg/ui/view.blood`, `pkg/ui/window/surface.blood` | `stream_overlay.blood` reserves the video slot via `v.surface` |
| Right / Middle / X1 / X2 mouse buttons & horizontal scroll | **Gap (left button + vertical scroll only on all 3 OS hosts)** | `pkg/ui/view.blood` (`MouseButton` doc), `linux/wayland_linux.c:574-586`, `linux/x11_linux.c:1221-1226`, `mac/shell_mac.m:1389-1406`, `win/shell_win.c:1234-1244` | `WindowBridgeCaps.secondary_mouse_buttons` + native input capture bridge |
| Raw relative mouse / pointer lock & confinement for gaming | **Gap (no lock/confine/warp/relative-delta API in `ui.Window`)** | `pkg/ui/window/shell.blood` (`set_cursor` only) | `WindowBridgeCaps.raw_relative_pointer_lock` + `CursorLockMode` in `backend.blood` |
| Zero-copy external video textures (DMA-BUF / IOSurface / D3D11) | **Partial gap (macOS Metal IOSurface/CVPixelBuffer yes; Win32 CPU-upload only; Linux stubbed `0`)** | `mac/shell_mac.m:3582-3606`, `win/shell_win.c:3386-3397`, `linux/shell_linux.c:2255-2263,2644-2652` | `VideoSurfaceBridge` (`slot_id`, `external_bound`, `frame_width`, `frame_height`) |
| OS file drag-and-drop into window (`UI_CAP_FILE_DROP`) | **Gap (`CapState.Reserved`, unwired in host ABI)** | `pkg/ui/window/caps.blood:26,162,167` | `WindowBridgeCaps.os_file_drop` + `Msg.FileDragEnter` / `Msg.FileDrop` |
| Full system-key interception (`Alt+Tab`, `Cmd+Tab`, Win/Super key) | **Gap (macOS Carbon `CAP_HOTKEYS` registers individual chords only; no full grab/passthrough)** | `pkg/ui/mac/shell_mac.m:4`, `pkg/ui/linux/AGENTS.md` | `WindowBridgeCaps.system_key_capture` + host-side key-hook bridge |
| Linux `ui.desktop` (file dialogs, open URL, notifications, file/PNG clipboard) | **Gap (Linux compiles `desktop_stub.c`, returning `BLOOD_DESKTOP_ERR_UNSUPPORTED`)** | `pkg/ui/desktop/package.blood:22-24`, `pkg/ui/desktop/desktop_stub.c:11-118` | Abstracted behind `UiBackend` (`copy_text`, clipboard, diagnostics) |
| Linux GPU host build deps & Wayland IME / modifier remapping | **Environment & host gap (`wgpu-native` v29 in `/usr/local`, no `text-input-v3`, `Ctrl`->`Cmd` bit 0)** | `pkg/ui/package.blood:27-44`, `pkg/ui/linux/AGENTS.md` | Headless tests run with zero GPU/display libs; live desktop build notes below |
| Per-canvas vector primitive budget (`CTX_STROKES = 256`, `CTX_TRIS = 128`) | **Hard limit** (overflow drops primitives and flags `LayoutRule.CanvasOverflow`) | `pkg/ui/canvas.blood` | Telemetry charts downsample to `<= 96` points before drawing |
| Workspace-root `package.lock` required for any `source: .Blood` member | **Workspace tooling rule** (`pkg_lock_check` looks only at `<ws_root>/package.lock`) | `compiler/drive_core/workspace/discover.blood:279-284,430-440` | Documented in Section 8 below |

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

- `hotkeys.blood` stores canonical modifier chords (`Ctrl`, `Alt`, `Shift`, `Cmd`) and supports editing both global/local hotkeys and the `Never send to host` list regardless of OS modifier remapping.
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

- `sparkline_canvas` and `bar_chart_canvas` in `blood/pkg/ui_app/widgets.blood` downsample any telemetry series (such as 300-sample `5m` or unbounded `Session` latency histories) to `<= 96` buckets before issuing canvas primitives, keeping stroke/triangle counts well under the `0.0.22` budget with zero overflow.

---

## 8. Workspace `package.lock` Requirement for `source: .Blood` Dependencies

### Evidence in Blood `0.0.22`

In `compiler/drive_core/workspace/discover.blood:279-284,430-440`, `pkg_found_checked` resolves `package.lock` exclusively at the workspace root (`join_root_rel(clean, "package.lock")`). Whenever any workspace member declares an external `Dep { source: .Blood }` (such as `planck.ui_app` depending on `ui` and `ui.tokens`), `blood check` / `blood test` / `blood lint` requires a workspace-root `package.lock` generated by `blood pkg lock` (otherwise failing with `error: package.lock: external dependency needs blood pkg lock`).
