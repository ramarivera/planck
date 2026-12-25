# Blood `0.0.22` Gaps — `planck.audio` (Linux)

Tracked compiler/stdlib gaps encountered while porting `pkg/audio` to Blood (`planck.audio`) on Linux with `blood 0.0.22 (#22a8a91f)`.

## 1. `blood bench` cannot benchmark `extern service` (FFI) code

### Minimal Reproducer

In any package defining an `extern service Native` (such as `libopus` bindings in `planck.audio`):

**Attempt A — `provide { Native }` inside `pub fn bench_*`:**
```blood
pub fn bench_opus_encode(mut b: std.perf.Bencher) -> u64 {
    provide { Native } {
        let acc: u64 = 0u64
        while b.step() {
            acc = acc.wrapping_add(Native.opus_encode(...).to_u64())
        }
        acc
    }
}
```
Fails `blood check` because `pub fn bench_*` is not treated as an effect root (unlike `main` and `test`):
```text
[check] rejected service_wiring: this call needs `planck.audio.Native`, which the enclosing definition does not hold — write `needs { planck.audio.Native }` on it, or provide it at the root
  hint: add `needs { planck.audio.Native }` after the return type (`fn f(...) -> R needs { planck.audio.Native }`), or at `main` or `test` provide a layer (`provide { MyLayer } { ... }`) or an `extern service` directly
```

**Attempt B — declare `needs { Native }` on `pub fn bench_*`:**
```blood
pub fn bench_opus_encode(mut b: std.perf.Bencher) -> u64 needs { Native } { ... }
```
Documented in Blood's `docs/guide/perf.md` as unsupported: `blood bench` rejects any matched benchmark declaring `needs` with exit code `1` (`unsupported_service_needs` in `--json`) before running any benchmark.

### Workaround Implemented

1. Pure-Blood audio hot paths (`bench_jitter_push_pop`, `bench_pcm_ring_write_read`, `bench_interleave_float_10ms`, `bench_put_read_pcm16_le_10ms`) are exported as normal `pub fn bench_*` functions in `blood/pkg/audio/audio_bench_tests.blood` and run directly under `blood bench -k planck.audio`.
2. FFI-backed `libopus` benchmarks (`opus_encode_10ms_stereo`, `opus_decode_10ms_stereo`, `opus_roundtrip_10ms_stereo`) use Blood's own `std.perf.Bencher` (`Bencher.with_config`, `b.step()`, `b.finish()`) inside `test "opus bencher micro-benchmarks (10ms stereo)"` (which is a valid root for `provide { Native }`) and emit full median/min/p95/allocs metrics under `PLANCK_BENCH_OPUS=1 blood test --release blood/pkg/audio/ -k "opus bencher" --show-output`.

## 2. No live OS audio I/O or Opus codec in Blood `0.0.22` stdlib / `pkg/audio`

Blood `0.0.22`'s bundled `pkg/audio` provides offline DSP, synthesis, and WAV file helpers, with no live audio device I/O (PulseAudio/PipeWire/ALSA) and no Opus encoder/decoder.

### Workaround Implemented

Two narrow C11 FFI shims compiled by `blood/pkg/audio/package.blood` (`ffi.linux`) and bound behind `priv` methods on `pub shareable extern service Native` (`blood/pkg/audio/ffi.blood`) with zero `std.Unsafe` in Blood code:
- `blood/pkg/audio/opus_shim.c` linking system `libopus` (`opus.blood`: linear `OpusEncoder` and `OpusDecoder`).
- `blood/pkg/audio/pulse_linux_shim.c` linking system `libpulse` (`pulse_linux.blood`: linear `PulsePlayer`, `PulseCapturer`, `PulseMicSink`, `OutputMuteGuard`, plus device enumeration and virtual mic module lifecycle).

## 3. `Vec<std.sync.Atomic<u32>>.get_view(idx)` inside `Shared.with` triggers `invalid_bir`

### Minimal Reproducer

In `SpscPcmRing` (`blood/pkg/audio/ring.blood`), indexing `slots: Vec<std.sync.Atomic<u32>>` via `if st.slots.get_view(idx) is .Some(slot) { slot.store(...) }` inside `r.inner.with { st => ... }` passes `blood check` cleanly, but fails lowering during `blood test` with:
```text
[lower] unsupported construct: invalid_bir (rule 44) (planck.audio:planck.audio.SpscPcmRing.push)
[lower] unsupported construct: invalid_bir (rule 33) (planck.audio:planck.audio.SpscPcmRing.pop)
```

### Workaround Implemented

Borrow the backing slice directly with `let slots: [std.sync.Atomic<u32>] = st.slots.view_of()` and index `slots[idx].store(...)` / `slots[idx].load(...)` (matching `std/sync/barrier_tests.blood`), which passes `check`, `lint`, and both dev and release tests cleanly.

