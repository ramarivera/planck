# Blood `0.0.22` Gaps — `planck.encode`, `planck.decode`, `planck.encode_nvenc`, `planck.decode_nvdec`

Tracked compiler/stdlib gaps encountered while porting `pkg/encode`, `pkg/decode` (+ `linuxdec` + `hostbuf`), `pkg/encode/nvenc`, and `pkg/decode/nvdec` to Blood on Linux with `blood 0.0.22 (#22a8a91f)`.

## 1. Closures cannot be stored in struct fields (`Backend.Open`, `Target.Accepts`)

### Minimal Reproducer

Go's `pkg/encode` (`Backend.Open`, `CodecBackend.Open`) and `pkg/decode` (`Backend.Open`, `Target.Accepts`) store closures in structs:

```blood
pub struct Backend {
    pub name: str,
    pub open: (Target, Config) -> Decoder fails { Error },
}
```

Blood `0.0.22` forbids storing closure types in struct fields or local bindings (`docs/guide/traps.md`).

### Workaround Implemented

- Replaced function-typed struct fields with typed value enums:
  - `planck.encode.BackendKind` (`.Vaapi`, `.Nvenc`, `.Fake { id: u32 }`)
  - `planck.decode.BackendKind` (`.Vaapi`, `.Nvdec`, `.LinuxAuto`, `.Fake { id: u32 }`)
  - `planck.decode.DmaBufAccept` (`.None`, `.Any`, `.LinearOnly`, `.Fourcc { nv12, p010, linear_only }`) with `.has_dmabuf_sink()` and `.accepts(fourcc, modifier)`
- `Registry.open` dispatches on `BackendKind` directly, preserving Go's vendor/codec registry semantics, `linuxdec` auto-selection, and deterministic unit testing with fake backends.

## 2. No runtime `dlopen`/`dlsym`, `memfd_create`, or writable `MAP_SHARED` `mmap` in `std`

### Minimal Reproducer

- `pkg/encode/nvenc` (`nvenc_linux.go`) and `pkg/decode/nvdec` (`nvdec_linux.go`) dynamically load `libcuda.so.1`, `libnvidia-encode.so.1`, and `libnvcuvid.so.1` via `dlopen`/`dlsym` at runtime so Linux binaries compile without the NVIDIA SDK and degrade cleanly on AMD/Intel hosts.
- `pkg/decode/internal/hostbuf/hostbuf_linux.go` allocates picture buffers via `memfd_create("planck-picture", MFD_CLOEXEC)`, `ftruncate`, and `mmap(PROT_READ | PROT_WRITE, MAP_SHARED)` so they can be shared both by CPU pointer and Linux fd.
- Blood `0.0.22`'s `std.sys.Fs` / `std.os` do not expose `dlopen`/`dlsym`, `memfd_create`, or writable `MAP_SHARED` mappings.

### Workaround Implemented

Three self-contained C11 shims compiled through `package.blood` (`ffi.linux`) and bound behind `pub shareable extern service` declarations (zero `std.Unsafe` in Blood code, zero build-time NVIDIA SDK dependency):
- `blood/pkg/encode_nvenc/nvenc_linux_shim.c`: runtime `dlopen("libcuda.so.1")` + `dlopen("libnvidia-encode.so.1")` using the exact NVENC ABI v12.2 struct layouts, returning structured `NotAvailable` on non-NVIDIA hosts.
- `blood/pkg/decode_nvdec/nvdec_linux_shim.c`: runtime `dlopen("libcuda.so.1")` + `dlopen("libnvcuvid.so.1")` + 8-slot memfd host-buffer pool using the exact FFmpeg `nv-codec-headers` 13.0 CUVID ABI layouts, returning structured `NotAvailable` on non-NVIDIA hosts.
- `blood/pkg/decode/hostbuf_shim.c`: `memfd_create("planck-picture", MFD_CLOEXEC)` + `ftruncate` + `mmap(PROT_READ | PROT_WRITE, MAP_SHARED)` backing `planck.decode.HostBufPool` with 256-byte row alignment and monotonic atomic serials.

## 3. No in-place mutable borrow of enum payloads in `match` (`cannot_mutate_immutable_borrow`)

### Minimal Reproducer

Unified handle wrappers `planck.encode.Encoder` and `planck.decode.Decoder` wrap heterogeneous non-`Copy` native handles (`.Vaapi(...)`, `.Nvenc(...)` / `.Nvdec(...)`, `.Fake(...)`). Mutating a matched enum variant payload in place fails `blood check`:

```blood
pub fn Encoder.force_idr(mut e: Encoder) {
    match e {
        .Vaapi(v) => v.force_idr()
        ...
    }
}
```

Diagnostic:
```text
[check] rejected cannot_mutate_immutable_borrow: pattern binding in `match` holds a copy of the scrutinee, so mutating it in place does not update the matched value — bind an explicit local copy (`let x = binding`), `match move` the scrutinee, or reconstruct and assign back to the scrutinee
```

### Workaround Implemented

Added a `.Closed` sentinel variant to both `planck.encode.Encoder` and `planck.decode.Decoder`. Every mutating method moves the inner handle out with `let prev = std.mem.replace(mut e, .Closed)`, runs `match move prev`, captures any fallible call with `try`, unconditionally moves the live handle back into `e` before propagating any error, and `.close()` leaves the value in `.Closed` (making close idempotent and preventing use-after-close).
