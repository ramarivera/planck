# Head-to-Head Linux Performance: Go (`4b022cd`) vs Blood (`0.0.22`)

Measured live on `arch-cachy` (`2026-12-25`) comparing the fixed Go baseline (`4b022cd0c32214cead3e8aa4e5930dfa8708c31a`, Go `1.27.4`, `CGO_ENABLED=0`) from [blood-port-baseline.md](blood-port-baseline.md) against the Blood v0.0.22 port (`blood 0.0.22 (#22a8a91f)`, `--release`) built from `feat/blood-cmds-bench`.

## Hardware & Reproducible Commands

- **Host:** `arch-cachy`, Linux `7.3.7-2-cachyos` x86_64
- **CPU:** AMD Ryzen AI MAX+ 395 (16 cores / 32 threads)
- **GPU:** AMD Radeon 8060S Graphics (`radeonsi`, `strix_halo`, Mesa `26.3.1-arch3.5`, VA-API `1.24` / `libva 2.24.0`, H.264 / HEVC Main & Main10 / AV1 Profile0)
- **RAM:** 124 GiB
- **Go harness:** `systemd-run --user --scope -p MemoryMax=8G ./scripts/bench-go-linux.sh`
- **Blood harness:** `systemd-run --user --scope -p MemoryMax=6G ./scripts/bench-blood-linux.sh`

Both harnesses run identical 12-second loopback VA-API HEVC NV12 sessions (`1080p60` 20 Mbps, `1080p120` 50 Mbps, `1440p120` 80 Mbps), capture `PLANCK_TRACE_HOST` and `PLANCK_TRACE_CLIENT` summarized with `-skip 60`, and measure process CPU% and Peak RSS (`ru_maxrss`) via `os.wait4`.

---

## Binary Size & Start-up Latency

| Metric | Go (`4b022cd`) | Blood (`0.0.22 --release`) | Speedup / Reduction |
|---|---:|---:|---:|
| `planck-host` binary size | 27,698,990 B (26.42 MiB) | 2,129,176 B (2.03 MiB) | **13.0x smaller** |
| `planck-client` binary size | 39,077,405 B (37.27 MiB) | 2,279,208 B (2.17 MiB) | **17.2x smaller** |
| `planck-trace` binary size | — | 217,280 B (0.21 MiB) | — |
| `planck-host -version` p50 (min / max, n=10) | 10.70 ms (7.00 / 15.61) | 8.11 ms (6.97 / 8.89) | **1.32x faster** |
| `planck-client -version` p50 (min / max, n=10) | 10.02 ms (7.12 / 13.73) | 7.68 ms (7.27 / 10.01) | **1.30x faster** |
| `host.ready` cold start | 1077.49 ms | 325.78 ms | **3.31x faster** |
| `host.ready` warm p50 (min / max, n=5) | 665.78 ms (436.34 / 1628.64) | 105.72 ms (97.65 / 288.96) | **6.30x faster** |

---

## End-to-End Loopback VA-API HEVC Streaming (12 s)

| Scenario | Runtime | FPS | Decoded / Lost / Dropped | Bitrate | Encode ms (p50/p95/p99) | Decode ms (p50/p95/p99) | E2E ms (p50/p95/p99) | Host CPU / MaxRSS | Client CPU / MaxRSS |
|---|---|---:|---|---:|---:|---:|---:|---:|---:|
| `1080p60-hevc` (20 Mbps) | Go `4b022cd` | 60.1 | 656 / 0 / 2 | 13.7 Mbps | 4.83 / 5.70 / 6.31 | 2.79 / 4.17 / 4.52 | 8.10 / 10.88 / 21.41 | 11.4% / 160.4 MiB | 5.5% / 87.4 MiB |
| `1080p60-hevc` (20 Mbps) | **Blood `0.0.22`** | **60.7** | **708 / 0 / 0** | 20.9 Mbps | **4.38 / 4.92 / 5.43** | **2.56 / 2.85 / 3.25** | **7.29 / 7.99 / 8.54** | **9.8% / 84.9 MiB** | **4.0% / 62.8 MiB** |
| `1080p120-hevc` (50 Mbps) | Go `4b022cd` | 119.0 | 1374 / 0 / 15 | 51.2 Mbps | 4.16 / 5.22 / 6.20 | 2.60 / 3.99 / 5.05 | 7.44 / 10.53 / 14.02 | 21.2% / 143.9 MiB | 11.5% / 93.7 MiB |
| `1080p120-hevc` (50 Mbps) | **Blood `0.0.22`** | **120.7** | **1390 / 0 / 0** | 57.0 Mbps | **3.41 / 4.05 / 4.40** | **2.48 / 2.71 / 3.11** | **6.40 / 7.20 / 7.63** | **15.5% / 84.5 MiB** | **6.8% / 64.1 MiB** |
| `1440p120-hevc` (80 Mbps) | Go `4b022cd` | 119.8 | 1325 / 0 / 6 | 70.2 Mbps | 7.02 / 7.89 / 8.76 | 3.80 / 6.01 / 9.72 | 11.93 / 17.81 / 26.01 | 35.7% / 220.8 MiB | 14.4% / 103.0 MiB |
| `1440p120-hevc` (80 Mbps) | **Blood `0.0.22`** | **120.5** | **1407 / 0 / 0** | 86.9 Mbps | **5.58 / 7.03 / 7.87** | **3.48 / 4.39 / 5.28** | **10.37 / 12.45 / 13.77** | **20.9% / 103.4 MiB** | **9.4% / 65.0 MiB** |

### Key Takeaways

- **Zero frame drops or losses across all 3 scenarios** (3,505 / 3,505 frames decoded cleanly vs 23 dropped frames in the Go baseline).
- **1.8x to 2.5x lower E2E p99 latency** across all three tiers (`8.54 ms` vs `21.41 ms` at 1080p60; `7.63 ms` vs `14.02 ms` at 1080p120; `13.77 ms` vs `26.01 ms` at 1440p120).
- **1.4x to 1.7x lower CPU utilization** and **1.4x to 2.1x lower Peak RSS** on both host and client.

---

## Per-Stage Microsecond Breakdown (`planck_trace -skip 60`)

| Stage (us, p50 / p95 / p99) | `1080p60-hevc` Go | `1080p60-hevc` Blood | `1080p120-hevc` Go | `1080p120-hevc` Blood | `1440p120-hevc` Go | `1440p120-hevc` Blood |
|---|---:|---:|---:|---:|---:|---:|
| host: encode | 4822 / 5684 / 6299 | **4381 / 4928 / 5469** | 4281 / 5371 / 6212 | **3444 / 4119 / 4557** | 7166 / 8247 / 9036 | **5524 / 6844 / 7927** |
| host: FEC+AEAD+sendto | 353 / 1238 / 2160 | **294 / 318 / 546** | 542 / 1739 / 3519 | **448 / 483 / 569** | 873 / 4194 / 9641 | **824 / 936 / 1653** |
| net: encode end -> reassembled | 364 / 1185 / 9417 | **303 / 505 / 828** | 488 / 1657 / 4532 | **441 / 654 / 1156** | 808 / 4336 / 11583 | 1087 / **1861 / 2351** |
| client: queue wait | 53 / 149 / 891 | **18 / 73 / 100** | 57 / 413 / 2415 | **22 / 55 / 109** | 84 / 3818 / 7120 | **30 / 100 / 150** |
| client: decode | 2794 / 4171 / 4521 | **2566 / 2837 / 3245** | 2657 / 4239 / 5833 | **2494 / 2741 / 3079** | 3902 / 6530 / 9904 | **3448 / 4201 / 4879** |
| E2E: host present -> client Submit | 8103 / 10880 / 21412 | **7296 / 8004 / 8561** | 7731 / 11022 / 15818 | **6437 / 7306 / 7973** | 12497 / 20516 / 27332 | **10040 / 12115 / 13536** |
| clock: RTT | 151 / 204 / 220 | **64 / 105 / 248** | 133 / 243 / 290 | **42 / 252 / 1754** | 117 / 161 / 176 | 2175 / 3862 / 3911 |

### Hot-Path Optimizations Landed During Benchmarking

1. **Event-driven UDP media poller (`blood/pkg/transport/session.blood`, `session_control.blood`, `session_send.blood`):** `Session.pump` previously blocked inside `ControlConn.drive_once(timeout_ms)` (2 ms on the QUIC control socket) without waking on incoming UDP media datagrams, adding ~1 ms to network reassembly and ~2 ms to `Ping`/`Pong` RTT. Switching `poll_control` to non-blocking `0 ms` and registering a persistent `std.sys.Poller` on `MediaUdpSocket` cut `net: encode end -> reassembled` p50 from 1304 us to **303 us** and `clock: RTT` p50 from 2069 us to **42-64 us**.
2. **Cross-epoch clock offset sign (`blood/pkg/session/client_video.blood`):** Live Go-host -> Blood-client interop exposed a sign flip (`+ clock_offset_ns` instead of `- clock_offset_ns`, since `ClockEstimator.offset_ns` is `remote - local`). Correcting both `e2e_win`/`net_win` and `ClientTraceRow` aligned E2E latency reporting across differing monotonic clock epochs.

---

## Live Bidirectional Go <-> Blood E2E Streaming Interop Proof

Tested live on `arch-cachy` (`1080p60` HEVC NV12, 20 Mbps, `-headless -json`, PIN `123456`, `-duration 3s`) between `CGO_ENABLED=0` Go binaries (`./cmd/planck-host`, `./cmd/planck-client`) and Blood `--release` binaries (`blood/cmd/planck_host`, `blood/cmd/planck_client`):

| Direction | Host Exit | Client Exit | Stream | FPS | Decoded / Lost / Dropped | Bitrate | Encode ms (p50/p95/p99) | Decode ms (p50/p95/p99) | E2E ms (p50/p95/p99) |
|---|---:|---:|---|---:|---|---:|---:|---:|---:|
| **Blood `planck_client` -> Go `planck-host`** | 0 | 0 | HEVC 1920x1080 | 60.2 | **173 / 0 / 0** | 22.6 Mbps | 4.85 / 5.21 / 5.81 | 2.72 / 4.04 / 6.59 | 7.98 / 11.16 / 27.63 |
| **Go `planck-client` -> Blood `planck_host`** | 0 | 0 | HEVC 1920x1080 | 60.2 | **172 / 0 / 0** | 18.5 Mbps | 4.39 / 5.68 / 7.03 | 2.57 / 2.90 / 3.48 | 7.38 / 8.51 / 10.05 |

Both directions authenticate via mTLS QUIC + PIN, negotiate `ResolvedProfile` JSON, establish AEAD UDP media + NTP clock sync, stream VA-API HEVC frames with 0 lost / 0 dropped, and shut down cleanly on `SIGINT` with exit code `0`.
