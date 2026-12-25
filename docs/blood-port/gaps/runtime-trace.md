# Blood `0.0.22` Gaps — Runtime Utilities & `planck-trace` (Lane 8)

Toolchain verified on: `blood 0.0.22 (#22a8a91f, store vintage #97d9c993)` on Linux `x86_64`.

Each gap below records the exact capability missing in Blood `0.0.22`, the smallest reproducible proof, and the workaround implemented in Lane 8 so nothing was silently dropped.

---

## 1. No Compile-Time File Embedding (`//go:embed` / `include_bytes!`)

- **Affected package:** `blood/pkg/assets` (`planck.assets`) vs Go `assets/` (`assets/embed.go`).
- **What Go does:** `//go:embed fonts/PlusJakartaSans-*.ttf ...` embeds fonts, SVG icons, app icons (`.png`, `.icns`, `.ico`), and `tokens.json` directly into the compiled binary.

### Minimal Reproducible Proof

Blood `0.0.22` has no compiler directive, attribute, or built-in macro for embedding files from disk into static byte arrays or strings at compile time. Attempting to use a hypothetical directive fails at parse time:

```blood
namespace repro.embed

// No @embed / include_bytes! syntax exists in Blood 0.0.22:
pub const TOKENS_JSON: str = @embed("tokens.json")
```

Verification against `blood guide language` and `blood map --sig 'std.*'` confirms no compile-time asset inclusion primitive exists in `0.0.22`.

### Implemented Workaround

- **`blood/pkg/assets/tokens.blood`**:
  - Implements a full DTCG `tokens.json` parser (`parse_tokens_json` + recursive `{group.token}` alias resolution) and filesystem loader (`load_tokens(path)`).
  - Ships `default_tokens() -> ThemeTokens` compiled directly into the binary with all verified `assets/tokens.json` values (matching Go's `internal/ui/theme/theme_tokens.go`), and unit tests verify `load_tokens("assets/tokens.json") == default_tokens()` against the real repository file.
- **`blood/pkg/assets/assets.blood`**:
  - Provides `AssetStore` over `std.sys.Fs` (`read_bytes`, `read_text`, `font_bytes`, `icon_svg`, `app_icon_bytes`, `load_tokens`) rooted at a configurable directory (repo `assets/` or installed bundle share dir).
  - Provides binary/format validators (`is_truetype_font`, `is_path_only_svg`, `parse_png_dimensions`, `validate_icns`, `parse_ico_sizes`) matching Go's `assets/embed_test.go`.
- **Unblock path:** Once Blood adds compile-time asset inclusion (or a build-time codegen step), `AssetStore` can swap its backing layer from `std.sys.Fs` to embedded byte slices without breaking callers.

---

## 2. No Standard-Library Real-Time Thread Scheduling / RTKit API

- **Affected package:** `blood/pkg/rtprio` (`planck.rtprio`) vs Go `internal/rtprio/`.
- **What Go does:** Calls `SYS_gettid`, `sched_setscheduler(0, SCHED_FIFO, ...)`, `pthread_setschedparam`, `setpriority(PRIO_PROCESS, tid, -15)`, and Linux RealtimeKit (`org.freedesktop.RealtimeKit1.MakeThreadHighPriority`) over D-Bus on Linux, and `pthread_set_qos_class_self_np(QOS_CLASS_USER_INTERACTIVE, 0)` on macOS.

### Minimal Reproducible Proof

Inspecting `std.os` and `std.sys` in `blood 0.0.22`:

```sh
blood map --sig 'std.*sched*'
blood map --sig 'std.*prio*'
```

Neither `std.os` nor `std.sys` exposes `sched_setscheduler`, `pthread_setschedparam`, `setpriority`, `gettid`, `pthread_set_qos_class_self_np`, or D-Bus client bindings.

### Implemented Workaround

- **`blood/pkg/rtprio/rtprio_shim.c`** (linked via `package.blood` `ffi.common.c_sources`):
  - Implements the minimal, self-contained C shim for Linux (`SYS_gettid`, `sched_setscheduler(SCHED_FIFO, 10)`, `pthread_setschedparam`, `setpriority(PRIO_PROCESS, tid, -15)`, plus runtime `dlopen("libdbus-1.so.3")` for RealtimeKit `MakeThreadHighPriority` so binaries link cleanly even without `-ldbus-1` dev headers) and macOS (`pthread_set_qos_class_self_np(QOS_CLASS_USER_INTERACTIVE, 0)`).
  - Adds `planck_rtprio_snapshot` / `planck_rtprio_restore` so callers can capture and restore thread scheduling state.
- **`blood/pkg/rtprio/rtprio.blood`**:
  - Wraps the shim in `pub shareable extern service RtPrioSys` and a testable `BoostOps` service (`BoostOps.Live` + `boost_thread_with`), plus a linear `BoostGuard` whose `restore(move g)` guarantees scheduling state restoration on scope exit.
  - Preserves Go's exact fallback chain (`SCHED_FIFO 10` -> `RealtimeKit` -> `nice -15`) and all 5 unit-test scenarios from `internal/rtprio/boost_test.go`.

---

## 3. No Production-Ready `std` TLS / HTTPS Client Layer

- **Affected package:** `blood/pkg/telemetry` (`planck.telemetry`) vs Go `internal/telemetry/` (`net/http` posting to `https://nom.telemetrydeck.com/v2/`).
- **What Go does:** Uses Go's stdlib `net/http.Client` with TLS (`crypto/tls`) to POST JSON batches over HTTPS with timeouts.

### Minimal Reproducible Proof

1. `std.sys.Net` in Blood `0.0.22` provides raw TCP/UDP sockets (`connect`, `listen`, `accept`, `send`, `recv_upto`, `shutdown_write`), with no TLS handshake or HTTP client in `std`.
2. Blood's first-party `pkg/tls` / `pkg/http` packages are explicitly marked pre-alpha / unaudited in Blood `0.0.22` (`SKILL.md`: *"Crypto ... and TLS (`pkg/tls`, `pkg/tls/io`, `pkg/http/tls`) are unaudited — not for production"*), and adding external `pkg/http` requires modifying `workspace.blood` `grants` (outside Lane 8's disjoint ownership).

### Implemented Workaround

- **`blood/pkg/telemetry/http.blood`**:
  - Defines a `pub shareable service Transport` (`fn post(endpoint: str, content_type: str, body: [u8], timeout_ns: i64) fails { TransportError }`) so production callers and tests can inject any transport cleanly.
  - Implements `pub layer HttpTransport: Transport needs { std.sys.Net, std.sys.Dns }`, a real HTTP/1.1 POST client over `std.sys.Net` + `std.sys.Dns` with connect timeouts and HTTP status validation.
  - Explicitly rejects `https://` URLs with `TransportError.UnsupportedScheme { scheme: "https" }` rather than downgrading or silently succeeding.
  - Verified end-to-end against a real loopback `127.0.0.1:0` TCP HTTP/1.1 server in `telemetry_tests.blood`.
- **Unblock path:** Once an audited TLS transport layer (either Blood `pkg/tls` post-audit or a C TLS/curl FFI layer in a dedicated transport package) is available, wire it as a `layer HttpsTransport: Transport` with zero changes to `planck.telemetry.Client`, `State`, or signal serialization.
