# Gap Proof: Blood `0.0.22` `pkg/quic` vs. Planck `planck-v1` mTLS Control Transport

- **Toolchain verified:** `blood 0.0.22 (#22a8a91f, store vintage #97d9c993)`
- **Upstream package inspected:** `pkg/quic` (`README.md`, `types.blood`, `ffi.blood`, `conn.blood`, `endpoint.blood`, `quic_shim.c`)
- **Planck reference:** `pkg/transport/identity.go`, `pkg/transport/keys.go`, `pkg/transport/client.go`, `pkg/transport/server.go`
- **Status:** Worked around via narrow native package `blood/pkg/quic_mtls` (`planck.quic_mtls`)

## Summary

Blood `0.0.22`'s first-party `pkg/quic` provides a clean QUIC v1 transport over `libngtcp2`, `libngtcp2_crypto_ossl`, and OpenSSL 3.5+/4.x, but cannot directly implement Planck's `planck-v1` control connection because it omits three required TLS 1.3 / mTLS primitives:

1. **Mutual TLS (mTLS) client certificates (`SSL_VERIFY_PEER | SSL_VERIFY_FAIL_IF_NO_PEER_CERT`):**
   - `pkg/quic/README.md` (line 67) explicitly notes: *"Does not yet expose 0-RTT session resumption / early data, client certificates (mTLS), server Retry token issuance, or active client connection migration."*
   - `quic.ClientConfig` (`pkg/quic/types.blood:222-229`) has no `cert_pem` / `key_pem` fields; `blood_quic_tls_client_new` (`pkg/quic/quic_shim.c:383-506`) never calls `SSL_CTX_use_certificate` or `SSL_CTX_use_PrivateKey`.
   - `quic.ServerConfig` (`pkg/quic/types.blood:235-244`) has no client-certificate requirement option; `blood_quic_tls_server_new` (`pkg/quic/quic_shim.c:508-625`) never calls `SSL_CTX_set_verify`, so the server never sends a TLS 1.3 `CertificateRequest`.
   - In `pkg/quic/quic_shim.c`, `SSL_CTX_set_verify` appears only twice — both in `blood_quic_tls_client_new` (lines 434 and 492) with a `NULL` verify callback — so there is no way to accept self-signed peer certificates during TLS and enforce strict SHA-256 leaf fingerprint pinning instead of CA chain validation.
2. **Peer leaf DER certificate / SHA-256 fingerprint extraction (`SSL_get1_peer_certificate`):**
   - Neither `pkg/quic/ffi.blood` (36 `blood_quic_*` symbols) nor `pkg/quic/conn.blood` exposes `SSL_get1_peer_certificate` or `i2d_X509`.
   - Planck identifies both host and client exclusively by `SHA-256(peer_leaf_cert_der)` (`transport.Fingerprint` / `transport.PinnedHost` / `AuthInfo.ClientFingerprint`). Without extracting the verified peer leaf DER bytes from the `SSL*` session, neither endpoint can pin or authenticate its peer.
3. **TLS 1.3 keying material export (`SSL_export_keying_material`, RFC 8446 §7.5):**
   - Neither `pkg/quic/ffi.blood` nor `pkg/quic/quic_shim.c` binds `SSL_export_keying_material`.
   - Planck derives all UDP media AEAD keys from `EXPORTER-planck-media-v1` (with 1-byte suite context) and binds pairing PIN proofs to the TLS session via `EXPORTER-planck-pair-v1` (with empty context). Without `SSL_export_keying_material`, a `pkg/quic` connection cannot derive keys compatible with Go's `tls.ConnectionState.ExportKeyingMaterial`.

Additionally, `std.crypto` in Blood `0.0.22` does not include an X.509 v3 ECDSA P-256 self-signed certificate builder matching Go's `transport.NewIdentity` / `config.LoadOrCreateIdentity`.

## Smallest Reproducible Example

Attempting to write Planck's `planck-v1` client and server control handshake against Blood `0.0.22`'s `pkg/quic` fails immediately at compile time on every required mTLS, pinning, and exporter operation:

```blood
// Minimal repro against Blood 0.0.22 `pkg/quic` (does not compile):
namespace planck.quic_gap_repro

fn try_planck_control(
    remote: std.sys.SocketAddr,
    client_cert_pem: std.bytes.Bytes,
    client_key_pem: std.bytes.Bytes,
    want_host_fp: [u8; 32],
) needs { quic.Native, std.sys.Net, std.sys.Clock, std.sys.Poll } fails { quic.Error } {
    // GAP 1: `quic.ClientConfig` has no `cert_pem` or `key_pem` fields.
    // Even if connected with `verify: .InsecureSkipVerify`, the client cannot
    // present a client certificate, so Go's `transport.ServerTLSConfig`
    // (`ClientAuth: tls.RequireAnyClientCert`) aborts the handshake with TLS
    // alert 116 (`certificate_required`).
    let cfg = quic.ClientConfig {
        server_name: "",
        alpn: ["planck-v1"],
        verify: .InsecureSkipVerify,
        // cert_pem: client_cert_pem, // ERROR: unknown field `cert_pem`
        // key_pem: client_key_pem,   // ERROR: unknown field `key_pem`
        transport: quic.TransportConfig {
            max_idle_timeout_ms: 30_000u64,
            keep_alive_ms: 5_000u64,
        },
    }
    let client = quic.Client.connect(remote, cfg)?
    defer client.destroy()

    // GAP 2: `quic.Client` / `quic.Connection` has no method to read the
    // peer's leaf X.509 DER certificate or SHA-256 fingerprint.
    // let fp: [u8; 32] = client.peer_cert_fingerprint()? // ERROR: no such method

    // GAP 3: `quic.Client` / `quic.Connection` has no RFC 8446 §7.5 exporter
    // wrapper around `SSL_export_keying_material`.
    // let pair_ekm = client.export_keying_material("EXPORTER-planck-pair-v1", b"", 32)? // ERROR: no such method
    // let media_ekm = client.export_keying_material("EXPORTER-planck-media-v1", [1u8], 56)? // ERROR: no such method
    let _ = (client_cert_pem, client_key_pem, want_host_fp)
}
```

On the server side, the symmetric gap occurs:

```blood
// `quic.ServerConfig` cannot request or require a client certificate:
let scfg = quic.ServerConfig {
    cert_pem: host_cert_pem,
    key_pem: host_key_pem,
    alpn: ["planck-v1"],
    // require_client_cert: true, // ERROR: unknown field `require_client_cert`
}
// Without `SSL_VERIFY_PEER | SSL_VERIFY_FAIL_IF_NO_PEER_CERT`, the server
// never requests a client certificate and cannot authenticate paired peers.
```

## Resolution in Planck

`blood/pkg/quic_mtls` (`planck.quic_mtls`) provides a narrow, self-contained C11 shim (`quic_mtls_shim.c`, adapting `libngtcp2` + `libngtcp2_crypto_ossl` + OpenSSL patterns from Blood's MIT-licensed `pkg/quic/quic_shim.c`) and linear-handle Blood wrappers that add:

- ECDSA P-256 self-signed X.509 v3 identity generation (`new_identity`), PEM load/save, and DER SHA-256 fingerprinting (`cert_fingerprint`) matching Go `transport.NewIdentity` / `config.LoadOrCreateIdentity`.
- Mandatory mTLS on both server (`SSL_VERIFY_PEER | SSL_VERIFY_FAIL_IF_NO_PEER_CERT` + custom accept callback so self-signed certificates complete TLS and are strictly verified by SHA-256 fingerprint) and client (`SSL_VERIFY_PEER` + custom accept callback + client leaf cert/key loaded on `SSL_CTX`, with optional strict pinned-fingerprint verification at connect time).
- `peer_cert_der()` and `peer_cert_fingerprint()` via `SSL_get1_peer_certificate` + `i2d_X509` + SHA-256.
- `export_keying_material(label, context, out_len)` via `SSL_export_keying_material` matching Go's `tls.ConnectionState.ExportKeyingMaterial` for both empty-context (`EXPORTER-planck-pair-v1`) and non-empty-context (`EXPORTER-planck-media-v1`) exports.
- Bidirectional and unidirectional QUIC streams (`open_bidi_stream`, `open_uni_stream`, `accept_stream`, `stream_write`, `stream_read`, `stream_finish`, `close`) with Planck's default 30 s idle timeout and 5 s keepalive.

## Windows x64 build

The host and client link the static ngtcp2 and ngtcp2_crypto_ossl libraries
and the OpenSSL DLL import libraries. On Zeph the tested versions are
ngtcp2 v1.26.0 and OpenSSL 3.5.4 x64. Use the x64 MSVC developer environment
with the Windows SDK. Configure ngtcp2 with CMake and the NMake Makefiles
generator. Set ENABLE_LIB_ONLY, ENABLE_OPENSSL and ENABLE_STATIC_LIB to ON,
ENABLE_SHARED_LIB to OFF and CMAKE_BUILD_TYPE to Release. Point
OPENSSL_ROOT_DIR, OPENSSL_SSL_LIBRARY and OPENSSL_CRYPTO_LIBRARY at the
same installation used by Blood. Build the install target.

Add both include directories to INCLUDE and CPATH, the ngtcp2 library
directory and OpenSSL lib/VC/x64/MD to LIB, and the OpenSSL bin directory to
PATH. Run `blood test --release blood/pkg/quic_mtls` before building
`blood/cmd/planck_host` and `blood/cmd/planck_client`. Both executables
need the matching OpenSSL DLLs at runtime.

The Blood host, client and GUI also link Opus for desktop audio. Build
[Xiph Opus 1.5.2](https://github.com/xiph/opus/tree/v1.5.2) at
`ddbe48383984d56acd9e1ab6a090c54ca6b735a6` with the same x64 MSVC environment.
Use CMake with Ninja, `CMAKE_BUILD_TYPE=Release` and `BUILD_SHARED_LIBS=OFF`,
then install the build. Add the installed `include/opus` directory to both
`INCLUDE` and `CPATH`, and the directory containing `opus.lib` to `LIB`.
Redistribute the Opus license in the [third-party notices](../../../THIRD_PARTY_NOTICES.md).

The host captures the selected output monitor. Use `-no-audio` to disable
capture or `-audio-device` to select an endpoint. On the client, `-no-audio`
disables negotiation and `-silent-audio` decodes without opening an output.
Application exclusions require a macOS process tap. If a requested exclusion
cannot be applied, video continues without desktop audio.

### Microphone passthrough

Each stream starts muted. In Audio settings, choose the client input and
turn on **Send microphone to host** while connected. The stream menu has
the same control. Muting, changing inputs or disconnecting closes capture.
Calibration never opens a microphone.

On the host, `-mic-device off` refuses microphone audio. Use `auto` for a
known virtual device or give its ID or part of its name. Linux can create
Planck Virtual Audio on demand. On Windows and macOS, install a supported
virtual audio device first. The host reports the input name to select in
the recording app. Muted Windows endpoints stay muted.

For a headless client, `-mic-tone` sends a synthetic 440 Hz tone without
opening a microphone. The JSON summary includes `mic_packets`, plus
`mic_device` or `mic_hint` when available. The microphone uses a separate
channel from desktop audio, so `-no-audio` leaves passthrough available.
