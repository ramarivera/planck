# Go Baseline Performance Target (Linux `arch-cachy`)

Measured on `2026-12-25` at fixed commit `4b022cd0c32214cead3e8aa4e5930dfa8708c31a` (upstream `planckdotgg/planck` `main`, Go `1.27.4`, `CGO_ENABLED=0`).

## Hardware & Software

- **Host:** `arch-cachy`, Linux `7.3.7-2-cachyos` x86_64
- **CPU:** AMD Ryzen AI MAX+ 395 (16 cores / 32 threads)
- **GPU:** AMD Radeon 8060S Graphics (`radeonsi`, `strix_halo`, Mesa `26.3.1-arch3.5`, VA-API `1.24` / `libva 2.24.0`, H.264 / HEVC Main & Main10 / AV1 Profile0 encode & decode)
- **RAM:** 124 GiB
- **Blood target toolchain:** `0.0.22` installed in `~/.blood`

## Reproducible Command

```sh
systemd-run --user --scope -p MemoryMax=8G ./scripts/bench-go-linux.sh
```

Each streaming scenario runs `planck-host -synth` against `planck-client -headless -json` over loopback (`127.0.0.1`, VA-API HEVC NV12, 12 s) with `PLANCK_TRACE_HOST` and `PLANCK_TRACE_CLIENT` summarized by `cmd/planck-trace -skip 60`. Process CPU% and Peak RSS (`ru_maxrss`) are captured via `os.wait4`.

## Binary Size & Start-up Time

| Metric | `planck-host` (Go) | `planck-client` (Go) |
|---|---:|---:|
| Binary size (`CGO_ENABLED=0`) | 27,698,990 B (26.42 MiB) | 39,077,405 B (37.27 MiB) |
| `-version` start-up p50 (min / max, n=10) | 10.70 ms (7.00 / 15.61) | 10.02 ms (7.12 / 13.73) |
| Host ready (`host.ready`) cold / warm p50 | 1077.49 ms / 665.78 ms (min 436.34, max 1628.64) | — |

## End-to-End Loopback VA-API HEVC Streaming (Target Numbers)

| Scenario | FPS | Decoded / Lost / Dropped | Bitrate | Encode ms (p50/p95/p99) | Decode ms (p50/p95/p99) | E2E ms (p50/p95/p99) | Host CPU / MaxRSS | Client CPU / MaxRSS |
|---|---:|---|---:|---:|---:|---:|---:|---:|
| `1080p60-hevc` (20 Mbps) | 60.1 | 656 / 0 / 2 | 13.7 Mbps | 4.83 / 5.70 / 6.31 | 2.79 / 4.17 / 4.52 | 8.10 / 10.88 / 21.41 | 11.4% / 160.4 MiB | 5.5% / 87.4 MiB |
| `1080p120-hevc` (50 Mbps) | 119.0 | 1374 / 0 / 15 | 51.2 Mbps | 4.16 / 5.22 / 6.20 | 2.60 / 3.99 / 5.05 | 7.44 / 10.53 / 14.02 | 21.2% / 143.9 MiB | 11.5% / 93.7 MiB |
| `1440p120-hevc` (80 Mbps) | 119.8 | 1325 / 0 / 6 | 70.2 Mbps | 7.02 / 7.89 / 8.76 | 3.80 / 6.01 / 9.72 | 11.93 / 17.81 / 26.01 | 35.7% / 220.8 MiB | 14.4% / 103.0 MiB |

### Per-Stage Microsecond Breakdown (`planck-trace -skip 60`)

| Stage (us, p50 / p95 / p99) | `1080p60-hevc` | `1080p120-hevc` | `1440p120-hevc` |
|---|---:|---:|---:|
| host: encode | 4822 / 5684 / 6299 | 4281 / 5371 / 6212 | 7166 / 8247 / 9036 |
| host: FEC+AEAD+sendto | 353 / 1238 / 2160 | 542 / 1739 / 3519 | 873 / 4194 / 9641 |
| net: encode end → reassembled | 364 / 1185 / 9417 | 488 / 1657 / 4532 | 808 / 4336 / 11583 |
| client: queue wait | 53 / 149 / 891 | 57 / 413 / 2415 | 84 / 3818 / 7120 |
| client: decode | 2794 / 4171 / 4521 | 2657 / 4239 / 5833 | 3902 / 6530 / 9904 |
| E2E: host present → client Submit | 8103 / 10880 / 21412 | 7731 / 11022 / 15818 | 12497 / 20516 / 27332 |
| clock: RTT | 151 / 204 / 220 | 133 / 243 / 290 | 117 / 161 / 176 |

## Hot-Path Micro-Benchmarks (`go test -bench=. -benchmem`)

| Benchmark | Time / op | Throughput | Allocs / op |
|---|---:|---:|---:|
| `pkg/fec` `BenchmarkEncodeDecode/fec0` (78 KB frame) | 8,721 ns | 8,944 MB/s | 0 |
| `pkg/fec` `BenchmarkEncodeDecode/fec20` | 35,212 ns | 2,215 MB/s | 8 (3,791 B) |
| `pkg/fec` `BenchmarkEncodeDecode/fec20/loss6pct` | 53,012 ns | 1,471 MB/s | 32 (14,637 B) |
| `pkg/transport` `BenchmarkSliceFEC/slice4/fec0` | 6,959 ns | 11,226 MB/s | 0 |
| `pkg/transport` `BenchmarkSliceFEC/slice4/fec20/noloss` | 20,467 ns | 3,817 MB/s | 8 (3,766 B) |
| `pkg/transport` `BenchmarkSliceFEC/slice4/fec20/loss6pct` | 37,127 ns | 2,104 MB/s | 32 (13,925 B) |
| `pkg/transport` `BenchmarkRawMediaPath` (AEAD seal+UDP+open) | 5,673 ns | 203 MB/s | 0 |
| `pkg/transport` `BenchmarkPacerWait` | 5,890 ns | 247 MB/s | 0 |
| `pkg/transport` `BenchmarkSessionVideo/loss0pct` | 4,457 us | 72 pkts/frame | 0 |
| `pkg/transport` `BenchmarkSessionVideo/loss2pct` | 6,373 us | 87 pkts/frame | 50 |
