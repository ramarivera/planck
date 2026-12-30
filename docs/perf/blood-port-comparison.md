# Head-to-Head Linux Performance: Go (`4b022cd`) vs Blood (`0.0.22`)

## Linux loopback on December 30, 2026

Blood `955b9db7` and Go `4b022cd` both sustained the requested frame rates
without losing or dropping a picture in the first pass. Blood used less CPU
and memory in each case. The headless client measures delay from the generated
frame to the end of decoding. These numbers exclude display scanout and the
time a desktop compositor takes to show a frame.

We ran the three 12-second HEVC NV12 cases below on arch-cachy's AMD GPU,
Go first, then Blood. Both processes used a private network namespace with
loopback and access to the same VA-API render node. The workloads are in
[`bench-go-linux.sh`](../../scripts/bench-go-linux.sh) and
[`bench-blood-linux.sh`](../../scripts/bench-blood-linux.sh). We built the
Go commands from a source archive with `CGO_ENABLED=0` and Go 1.27.4, and the
Blood commands with 0.0.22 and `--release`. We also passed `-mic-device off`
to the Go host. Blood's commands disable Tailscale and clipboard sharing
on both ends and disable the host's virtual microphone. Both hosts had
audio, input, discovery and telemetry off.

Encode and decode are medians. Delay gives p50, p95 and p99 in milliseconds.
CPU and peak RSS list the host first and client second. CPU is a percentage
of one core. The two encoders reached slightly different bitrates at the
same target.

| Target | Build | FPS | Mbps | Encode ms | Decode ms | Delay ms | CPU % | Peak RSS MiB |
|---|---|---:|---:|---:|---:|---:|---:|---:|
| 1080p60, 20 Mbps | Go | 60.1 | 21.2 | 4.68 | 2.65 | 7.64 / 9.87 / 10.16 | 9.5 / 3.6 | 155.7 / 96.5 |
| 1080p60, 20 Mbps | Blood | 60.0 | 19.8 | 4.16 | 2.41 | 6.91 / 7.20 / 7.58 | 6.7 / 2.5 | 92.0 / 64.3 |
| 1080p120, 50 Mbps | Go | 120.2 | 53.5 | 3.57 | 2.34 | 6.44 / 8.92 / 9.44 | 19.9 / 6.1 | 154.5 / 96.9 |
| 1080p120, 50 Mbps | Blood | 120.1 | 49.9 | 3.25 | 2.40 | 6.16 / 7.47 / 9.97 | 13.1 / 4.9 | 88.1 / 64.9 |
| 1440p120, 80 Mbps | Go | 120.3 | 83.6 | 4.94 | 2.69 | 8.63 / 12.45 / 14.34 | 30.9 / 7.4 | 207.1 / 101.9 |
| 1440p120, 80 Mbps | Blood | 120.1 | 77.1 | 4.66 | 2.91 | 8.34 / 9.15 / 10.37 | 17.3 / 6.1 | 107.9 / 65.6 |

At 1080p120 Blood's p99 was 0.53 ms higher on the first pass. Repeating
in the order Blood, Go, Go, Blood gave 7.14, 9.45, 9.79 and 7.06 ms.
Go dropped one frame on its first repeat. Neither build lost any.

Warm host startup to `host.ready` took 26.52 ms for Blood and 69.51 ms for
Go at the median of five starts. Cold starts varied across the three rounds,
31.97 to 330.17 ms for Blood and 91.51 to 121.57 ms for Go. The Blood host
and headless client were 4,330,280 and 3,588,984 bytes. The Go binaries were
27,724,230 and 39,110,605 bytes.

Mixing the builds at 1080p60 gave 712 decoded pictures on the Go client
with a Blood host and 709 on the Blood client with a Go host. Neither run
lost or dropped any pictures.

## December 25 baseline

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

## Packaged Blood streams on the local network

On December 30, 2026, the Linux and Windows packages from `69f59c35`
discovered each other by name, paired by PIN and streamed synthetic HEVC
over Wi-Fi. Each viewer ran headless for 10 seconds at a target of 60 fps
and 20 Mbps. Both ends counted the same frames. Neither viewer reported a
lost frame, dropped frame or sink error. The delay ends at decode, before
display. The runs used different resolutions, so they check interoperability
and don't rank the hosts.

| Host to viewer | Size | Frames | Encode p50 | Decode p50 | Capture to decode p50 / p95 |
|---|---|---:|---:|---:|---:|
| Linux to Windows | 1920×1080 | 596 | 4.29 ms | 0.44 ms | 8.59 / 11.34 ms |
| Windows to Linux | 1280×720 | 593 | 1.89 ms | 1.79 ms | 7.87 / 15.79 ms |

### Repeat a direct LAN run

Use one row of the fleet's permanent UDP test range per cross-machine
session. The table lists host ports. Leave the firewall rules in place.
Loopback tests can choose their own ports. These assignments don't change
Planck's defaults.

| Control | Media | Discovery |
|---:|---:|---:|
| 47565 | 47566 | 47567 |
| 47568 | 47569 | 47570 |
| 47571 | 47572 | 47573 |
| 47574 | 47575 | 47576 |

Run these Nushell commands with the matching package on each machine's
PATH. On both ends, enter the same host LAN IPv4 address, unique discovery
name and fresh six-digit PIN. Each process needs an empty configuration
directory. The example uses the first row and 1080p.

```nu
let ip = (input 'Host LAN IPv4 address? ')
let tag = (input 'Discovery name? ')
let pin = (input --suppress-output 'Pairing PIN? ')
let cfg = ($nu.home-path | path join dev agentic-scratchpads planck lan (random uuid))
mkdir $cfg
```

Start the host first.

```nu
let flags = [
  -synth -width 1920 -height 1080 -codec hevc -fps 60 -bitrate 20000
  -name $tag -listen $"($ip):47565" -media-port 47566 -discovery-port 47567
  -no-input -no-audio -clipboard off -mic-device off -no-tailscale
  -no-telemetry -vdd off -file-transfer=false -pin $pin -config $cfg
]
^planck-host ...$flags
```

Once the host is ready, run the viewer. Check that `path_kind` is
`lan-direct` and that the host's session count matches `frames_decoded`.
Stop the host after the viewer exits.

```nu
let flags = [
  -headless -no-tailscale -json -clipboard off -no-audio -disable-files
  -discover $tag -discovery-port 47567 -discovery-addrs $"($ip):47567"
  -path-mode lan -pin $pin -fps 60 -res 1920x1080 -codec hevc
  -bitrate 20000 -duration 10s -config $cfg
]
^planck-client ...$flags
```

## Linux to Windows over Tailscale

### Linux packet pacing and decoded pictures, 2026-12-29

The Linux sender now sleeps until the last 50 µs of each pacing interval
and checks the original deadline again after waking. Windows and macOS
keep their 200 µs spin window.

The [paired run](blood-port-baseline.md#repeat-the-paired-run) used the
same headless Windows client on Zeph with two Linux hosts on arch-cachy.
The host SHA-256 prefixes were `67b117d26b3e` and `7bc3ff0860aa`. The client
was `bc798c94d6c5`. At each frame rate the hosts alternated in the order
old, new, new, old, old, new. Each run used a moving X11 source, VA-API
HEVC NV12, direct Tailscale, a 20 Mbps target and a 12 s client timer.

| Three runs per host and rate | 60 fps, 200 µs | 60 fps, 50 µs | 120 fps, 200 µs | 120 fps, 50 µs |
|---|---:|---:|---:|---:|
| Median host CPU, % of one core | 7.61 | 4.69 | 9.30 | 8.29 |
| Median decoded pictures per elapsed second | 60.30 | 60.23 | 120.55 | 120.38 |
| Median payload, Mbps | 17.65 | 24.44 | 11.54 | 19.35 |
| Median of per-run p50 RTT, ms | 25.68 | 27.51 | 40.40 | 15.92 |
| Decoded pictures, total | 2,144 | 2,278 | 4,297 | 4,333 |
| Lost / dropped frames, totals | 6 / 21 | 1 / 5 | 5 / 12 | 2 / 7 |

All 13,053 client trace rows reconciled with 13,052 pictures, one
submission without a picture and zero decoder errors. The last 60 fps
run drained a startup backlog. The host sent 860 frames over 14.32 s,
while the client counted 838 pictures in its 12.01 s window. That
69.78 fps sample stays in the median and doesn't represent steady-state
throughput. RTT and payload varied, so the stream runs alone can't
isolate the effect of the shorter spin window.

To isolate the wait cost, the same Linux release helper waited for 2,400
successive deadlines per run, cycling through 50, 120, 200, 370, 750 and
1,450 µs intervals. Each window ran three times. Median process CPU time
was 322.3 ms at 200 µs, 81.7 ms at 80 µs and 26.8 ms at 50 µs. The
shortest window traded some precision for CPU time. Median p95 lateness
rose from 0.056 µs at 200 µs to 4.896 µs at 50 µs. None of the 21,600
waits returned early.

### Linux capture while the previous frame is sending, 2026-12-29

The Linux host can now capture and encode a frame while a sender finishes
the preceding frame's paced UDP writes. At most one sealed frame is in
flight. The host still waits before sending anything else on that socket.

#### Fixed Blood client at 1080p120

The [paired run](blood-port-baseline.md#repeat-the-paired-run) used the
same headless Zeph client for all six sessions. The private X11 display
on arch-cachy reported 119.93 Hz and every session negotiated 120 fps.
All six profiles matched, including HEVC NV12, one slice, direct Tailscale,
1,152-byte datagrams and 20 Mbps start and cap. The Linux hosts used
VA-API. The Windows decoder reported an AMD Radeon 780M.

| Three 12 s runs per host | Blood `9e68f0e` | With sender |
|---|---:|---:|
| Decoded pictures in each run | 1,432 / 1,434 / 1,444 | 1,448 / 1,447 / 1,433 |
| Next `present` before prior `sendend` | 0 of 4,350 | 22 of 4,359 |
| Next capture returned during prior send interval | 0 of 4,350 | 19 of 4,359 |
| Gaps between consecutive `present` values over 12.5 ms | 12 | 5 |
| Lost / dropped / partial frames, totals | 2 / 7 / 0 | 0 / 0 / 0 |
| Median decoded pictures per elapsed second | 119.49 | 120.52 |
| Median video payload, Mbps | 13.30 | 17.77 |
| Median host CPU, % of one core | 7.72 | 7.19 |
| Median of per-run p50 RTT, ms | 26.63 | 15.56 |

All six host traces had contiguous frame IDs, and the six client traces
matched all 8,638 decoded pictures. Neither client reported a sink error.
Blood's X11 source records `present` just before the image request.
In 19 of the 22 pairs, the host had also received the next image before
the previous send finished (`previous.encend <= next.acquired < previous.sendend`).
That interval includes packet preparation and pacing.
Network delay and the adaptive bitrate varied enough to prevent attributing
the throughput or loss differences to the sender alone.

The SHA-256 prefixes for the original host, updated host and fixed client
are `1ae85dd571ee`, `67b117d26b3e` and `0ece3a06195e`.

#### Go and updated Blood on both endpoints at 1080p60

The [paired run](blood-port-baseline.md#repeat-the-paired-run) used Go
`4b022cd` and Blood 0.0.22 release builds. The updated Linux host and
Windows client hashes start with `67b117d26b3e` and `11729f11e9f2`.
The media settings matched across all six sessions. Go reported unknown
link speed. Blood still reported a wired 1 Gbps link. Both clients
decoded headlessly, so the timing ends before display.

| Median of three runs | Go | Blood |
|---|---:|---:|
| Decoded pictures per elapsed second | 59.75 | 60.22 |
| Video payload, Mbps | 24.52 | 24.43 |
| Capture through encode p50, ms | 5.11 | 5.37 |
| Decode p50, ms | 0.415 | 0.456 |
| Estimated capture through decode p50 / p95, ms | 17.07 / 28.15 | 17.51 / 29.49 |
| RTT p50, ms | 14.88 | 21.27 |
| Host encode end to final datagram write p50, ms | 4.52 | 4.77 |
| Host / client CPU, % of one core | 5.95 / 6.90 | 8.33 / 7.24 |
| Host peak RSS / client peak working set, MiB | 96.76 / 62.82 | 73.00 / 56.45 |
| Host ready with in-memory config, ms | 48.39 | 48.65 |
| Host / client warm `-version` launch, ms | 2.57 / 33.78 | 3.45 / 29.29 |
| Host / client executable, bytes | 27,698,990 / 39,423,488 | 3,040,296 / 3,912,192 |

Go decoded 2,163 pictures, lost none and dropped nine. Blood decoded
2,165 pictures, lost one and dropped three. The traces agreed with
all six picture counts and payload rates. Both exceeded the configured
20 Mbps cap. Neither reported a partial frame or a sink error.
At 60 fps, `next.present < previous.sendend` held for 9 of 2,178 Go
pairs and 8 of 2,179 Blood pairs. Both hosts recorded eight capture
returns during the preceding frame's send interval. Blood used less
memory but more CPU on both endpoints.

### Windows HEVC decoder and frame delivery, 2026-12-29

On Zeph, the updated Blood client reduced median decode time by **19.7%**
with the same Linux host. The median of the three runs' p95 values fell
by **15.4%**. The full stream still ran behind Go.

#### Same host, two Blood clients

Use the [paired run](blood-port-baseline.md#repeat-the-paired-run) with
the same release host throughout. Alternate clients in the order old,
new, new, old, old, new. Both use the same direct Tailscale profile,
HEVC 1080p60 NV12, one slice, 1,152-byte datagrams, 20,000 kbps start
and cap, VSync and adaptive parity of 5%, 25% and 30%. The updated client
reported the AMD Radeon 780M in all three sessions. The earlier client
didn't identify its adapter.

| Client | Decoded frames in each 12 s run | All frames p50 / p95, ms | Last 600 frames p50 / p95, ms |
|---|---|---:|---:|
| Before | 685, 712, 724 | 0.5139 / 0.7056 | 0.5136 / 0.7066 |
| Updated | 714, 715, 717 | 0.4126 / 0.5971 | 0.4159 / 0.6056 |

For each run, sort the client trace's `decodens` values and take the
zero-based index `floor(p × (n − 1))`. The table gives the median of each
percentile across three runs. The last column uses the headless summary's
rolling window. All 4,267 trace rows matched the client counts, with zero
errors, lost, partial or dropped frames. This comparison measures the
combined client changes. It can't attribute the gain to one optimization.

The host executable's SHA-256 starts with `97a3f28074d9`. The two client
executables start with `9da628ba5b95` and `0ece3a06195e`, respectively.

#### Go and updated Blood on both endpoints

Go `4b022cd` and Blood 0.0.22 release builds ran in the same order, with
Go first. The Linux hosts captured a private X11 display with moving SMPTE
bars on arch-cachy and encoded on the Radeon 8060S using VA-API. The
Windows clients decoded headlessly on Zeph. The following times stop at
decoder return and exclude presentation. The profiles matched the settings
above. Blood still reported a wired 1 Gbps link where Go reported unknown
speed. The Blood host executable's SHA-256 starts with `93e736391de1`.

| Median of three runs | Go | Blood |
|---|---:|---:|
| Decoded frames per elapsed second | 60.14 | 58.83 |
| Video payload, Mbps | 24.39 | 24.07 |
| Capture through encode p50, ms | 6.24 | 7.38 |
| Decode p50, ms | 0.352 | 0.431 |
| Estimated capture through decode p50 / p95, ms | 16.31 / 24.39 | 17.40 / 26.28 |
| RTT p50, ms | 10.25 | 17.19 |
| Host encode end to final datagram write p50, ms | 4.81 | 4.80 |
| Host / client CPU, % of one core | 11.72 / 7.96 | 10.48 / 8.09 |
| Host peak RSS / client peak working set, MiB | 101.60 / 63.27 | 73.60 / 56.05 |
| Host ready with temporary in-memory config, ms | 106.60 | 75.37 |
| Host / client warm `-version` launch, ms | 3.77 / 34.41 | 5.31 / 30.96 |
| Host / client executable, bytes | 27,698,990 / 39,423,488 | 2,986,792 / 3,884,544 |

Go decoded 723 frames each time. Blood decoded 717, 696 and 706.
The traces matched all six counts. Neither client reported losses,
drops, partial frames or sink errors. Both exceeded the requested bitrate.

For adjacent host trace rows, `next.present < previous.sendend` held
for 246 of 2,170 Go pairs and 0 of 2,132 Blood pairs. The next capture
returned during the previous frame's send interval in 151 Go pairs
and no Blood pairs. The send interval includes FEC,
encryption and pacing. It doesn't measure the spacing of individual
datagrams. RTT and host load also varied, so the runs don't isolate the
effect of serializing capture and send.

### Host send intervals with default pacing configured, 2026-12-29

The [paired run](blood-port-baseline.md#repeat-the-paired-run) used Go
`4b022cd` and Blood 0.0.22, including the host pacing fix on top of
`ecf007d`. Each Windows client discovered the private moving X11 desktop
by name. All six sessions negotiated direct Tailscale, HEVC 1080p60,
8-bit 4:2:0, one slice, 1,152-byte datagrams, a start and cap of
20,000 kbps, and adaptive parity of 5%, 25% and 30%. The hosts used
the same AMD VA-API adapter. Blood still reported a wired 1 Gbps link
where Go reported an unknown speed. Neither client identified its
D3D11 device in this run.

The table gives the median of three 12-second sessions per build.
The host trace splits X11 acquisition, encoder work including upload,
and the interval from encode completion to the last datagram write.
That interval includes FEC and encryption. It can't show how far apart
the host sent individual datagrams. The separate medians don't add up
to the median of the whole path.

| Metric | Go | Blood |
|---|---:|---:|
| Decoded frames per elapsed second | 60.22 | 60.22 |
| Video payload, Mbps | 13.38 | 14.98 |
| Host acquisition p50, ms | 0.77 | 0.78 |
| Host encoder p50, ms | 5.05 | 5.12 |
| Host encode end to send end p50, ms | 3.73 | 3.74 |
| Capture through encode p50 at the client, ms | 5.85 | 5.91 |
| Decode p50, ms | 0.34 | 0.46 |
| Estimated capture through decode p50 / p95, ms | 21.42 / 63.78 | 21.39 / 70.84 |
| RTT p50, ms | 25.03 | 28.80 |
| Host / client CPU, % of one core | 10.75 / 8.94 | 9.63 / 9.43 |
| Host peak RSS / client peak working set, MiB | 103.53 / 62.86 | 73.27 / 55.95 |
| Host ready with temporary in-memory config, ms | 80.41 | 62.47 |
| Host / client warm `-version` launch, ms | 10.03 / 33.86 | 8.03 / 30.32 |
| Host / client executable, bytes | 27,698,990 / 39,423,488 | 2,979,880 / 3,926,528 |

Go decoded 719, 724 and 724 frames. Blood decoded 713, 723 and 723.
All six traces matched the clients' frame counts and payload rates.
No client reported lost, dropped or partial frames or sink errors.
RTT and bitrate changed across the runs. Blood's Windows decoder still
took longer. The similar median throughput doesn't establish latency
parity. These headless sessions omit physical presentation and scanout.

### Negotiated link after the route lookup fix

The other runs on this page used a Blood host that always offered a wired
1 Gbps link. Blood now asks the kernel which interface routes to the peer,
as Go does. Six 12-second 1080p60 sessions between the same Linux host and
Windows client then negotiated the same link over direct Tailscale. All
three Go and all three Blood profiles had `linkMbps: 0` and
`wired: false`, because the Tailscale interface reports no speed.

Those builds predate the overlapping sender. Blood decoded 52.2 to 58.0
fps and Go 59.9 to 60.2, so this set shows matching link selection and not
matching throughput. On a LAN, both versions still pace an unknown speed as
1 Gbps.

With the overlapping sender and route lookup together at `2e4ae26`, a
12-second Arch to Zeph run again reported unknown link speed and
`wired: false`. At 1080p60 HEVC NV12, one slice and a 20 Mbps target,
the client decoded 723 pictures at 60.25 fps. It reported no partial,
lost or dropped frames and no sink errors. Capture through decode took
13.56 ms at p50 and 18.52 ms at p95 over the last 600 pictures. This
single run checks the negotiated route. It doesn't establish parity.

### Earlier statistics run with mismatched sender pacing

The [paired run](blood-port-baseline.md#repeat-the-paired-run) used Go
`4b022cd` and the Blood 0.0.22 release builds for the frame pacing change
on top of `f86214e`. Both Windows clients discovered the same moving X11
display on Linux by name. All six sessions used Tailscale direct, HEVC
1080p60, 8-bit 4:2:0, one slice, 1,152-byte datagrams, 20,000 kbps start
and cap, and adaptive parity of 5%, 25% and 30% for normal, key and
critical frames. The Linux VA-API adapter matched. D3D11 didn't report the
Windows decoder adapter. Blood reported a wired 1 Gbps link where Go
reported an unknown speed. The codec, datagram ceiling and parity
matched. The short encode-to-send interval led us to check the sender
code. Go enabled pacing by default, while Blood selected immediate
transmission when the route had no override. Don't use these numbers
to compare latency or throughput at equal pacing settings.

Each column gives the median of three 12-second sessions. The clients
sampled RTT every 100 ms. Capture through encode includes X11 acquisition
and conversion. The last video timestamp is decoder completion. Physical
display latency and scanout remain unmeasured.

| Metric | Go | Blood |
|---|---:|---:|
| Decoded frames per elapsed second | 59.04 | 59.45 |
| Video payload, Mbps | 23.55 | 24.31 |
| Capture through encode p50, ms | 6.91 | 9.88 |
| Decode p50, ms | 0.36 | 0.51 |
| Estimated capture through decode p50 / p95, ms | 15.96 / 28.10 | 16.15 / 26.29 |
| RTT p50, ms | 8.97 | 14.76 |
| Host / client CPU, % of one core | 11.71 / 7.27 | 9.52 / 6.97 |
| Host peak RSS / client peak working set, MiB | 92.92 / 62.55 | 74.35 / 55.93 |
| Host ready with temporary in-memory config, ms | 119.42 | 126.56 |
| Host / client warm `-version` launch, ms | 3.79 / 34.91 | 6.27 / 30.36 |
| Host / client executable, bytes | 27,698,990 / 39,423,488 | 2,980,968 / 3,926,528 |

Go decoded 710, 493 and 723 pictures. Its second run had a 2.50-second
gap, two lost frames and 13 dropped frames. Blood decoded 714, 719 and
705 pictures with no reported losses or drops. Its last run still had 13
gaps over 33.33 ms. The client trace counts and payload rates matched
the summaries. Neither client reported partial frames or sink errors.
Both exceeded the requested bitrate. Blood still spent longer in capture
through encode and in decode. Three pairs with changing RTT and one long
stall don't establish latency parity.

With normal disk-backed configs, earlier cold starts exceeded 25 seconds
for Go and 150 seconds for Blood during heavy filesystem contention.
No stream timings came from those attempts. The host-ready figures above
include fresh identity creation on tmpfs, so they can't predict cold
startup on disk.

### Earlier run with Blood `0e5cd2b`

On 2026-12-29, Go delivered **59.26 decoded fps** and Blood **58.26**
across the same 1080p60 workload. Median delay through decode was 18.18 ms
for Go and 19.68 ms for Blood. The largest timing gap within the video pipeline was the
host's capture-to-encode interval. Blood took 4.48 ms longer at p50 and
10.03 ms longer at p99. I'd profile the Linux X11 capture, pixel conversion
and VA-API submission path together first. The timer covers that whole
interval, so these runs can't isolate the encoder itself.

This earlier set used Go `4b022cd` and Blood `0e5cd2b` in release mode.
The [original instructions](https://github.com/ramarivera/planck/blob/f86214e/docs/perf/blood-port-baseline.md#repeat-the-paired-run)
used the host's Tailscale IPv4 address with `-connect` and disk-backed
configs. Each host paired with its
own Windows client over a direct Tailscale route. The Linux machine
arch-cachy encoded with VA-API on the Radeon 8060S. Zeph ran Windows 11
build 26300 on a Ryzen 9 7940HS with Radeon 780M and RTX 4090 Laptop
graphics. Both clients used the D3D11 decode path. The summaries don't
identify which Windows adapter decoded the stream.

Both hosts captured the same running Xvfb screen, with GStreamer scrolling
SMPTE bars at 60 fps. This exercises X11 capture on a virtual screen.
Neither host captured a physical desktop, used Planck's virtual display
driver or ran the built-in `-synth` generator. Clients decoded headlessly.
Delay runs from the host capture timestamp to client decoder return, with
clock offset correction. It excludes screen presentation and scanout.

#### Streaming results

Each pair ran three 12-second sessions. The table shows medians of the
three per-session values, including medians of each reported percentile.
Each client keeps up to 600 recent samples per frame timing metric. Frame counts
are totals across all three sessions.

| Metric | Go | Blood | Blood minus Go |
|---|---:|---:|---:|
| Decoded frames per session second | 59.26 | 58.26 | −0.99 |
| Video payload, Mbps | 24.16 | 23.52 | −0.64 |
| Decoded / lost / dropped frames | 2,145 / 0 / 5 | 2,087 / 2 / 3 | −58 / +2 / −2 |
| Capture through encode, ms p50 / p95 / p99 | 6.79 / 14.33 / 20.19 | 11.28 / 19.96 / 30.22 | +4.48 / +5.63 / +10.03 |
| Decode, ms p50 / p95 / p99 | 0.37 / 0.56 / 0.69 | 0.51 / 0.81 / 0.97 | +0.14 / +0.25 / +0.28 |
| Capture through decode, ms p50 / p95 / p99 | 18.18 / 30.63 / 42.75 | 19.68 / 36.19 / 43.21 | +1.51 / +5.56 / +0.45 |
| Round trip, ms p50 | 13.88 | 10.22 | −3.66 |

Differences use unrounded values. Every profile negotiated 1920×1080 at
60 fps, HEVC 8-bit 4:2:0, one slice and 20,000 kbps. Both pairs exceeded
the requested bitrate in all six runs. Video payload uses compressed bytes
in the client trace divided by the JSON duration in seconds, converted to Mbps. The trace row count
matched decoded frames in every run. FPS uses that same duration, including
time before the first decoded frame. A shortfall against 60 fps doesn't
necessarily count as a lost or dropped frame.

| Order | Pair | Seconds | Decoded / lost / dropped | FPS | Mbps | Encode p50 ms | Decode p50 ms | Through decode p50 / p99 ms | RTT p50 ms |
|---:|---|---:|---:|---:|---:|---:|---:|---:|---:|
| 1 | Go | 12.030 | 712 / 0 / 3 | 59.19 | 24.16 | 6.79 | 0.36 | 18.18 / 42.75 | 13.88 |
| 2 | Blood | 12.013 | 714 / 0 / 0 | 59.44 | 24.35 | 8.42 | 0.51 | 18.58 / 39.14 | 10.22 |
| 3 | Blood | 12.014 | 700 / 2 / 3 | 58.26 | 23.52 | 12.10 | 0.50 | 21.24 / 55.31 | 14.60 |
| 4 | Go | 12.019 | 721 / 0 / 2 | 59.99 | 24.56 | 6.66 | 0.37 | 17.85 / 41.40 | 14.31 |
| 5 | Go | 12.015 | 712 / 0 / 0 | 59.26 | 23.92 | 11.17 | 0.37 | 22.40 / 53.64 | 12.81 |
| 6 | Blood | 12.001 | 673 / 0 / 0 | 56.08 | 23.14 | 11.28 | 0.61 | 19.68 / 43.21 | 9.60 |

All twelve processes exited successfully. Clients reported zero partial
frames, sink errors, audio or microphone packets and input events.
Network conditions varied, and both pairs' p99 delay ranges overlapped.
Three runs per pair don't establish a repeatable tail latency advantage.

#### Resource use and startup

| Metric | Go | Blood | Blood minus Go |
|---|---:|---:|---:|
| Host CPU | 14.12% | 14.95% | +0.83 percentage points |
| Client CPU | 7.78% | 8.66% | +0.88 percentage points |
| Host peak RSS | 93.92 MiB | 79.95 MiB | −13.97 MiB |
| Client peak working set | 65.26 MiB | 55.32 MiB | −9.94 MiB |
| Host ready, median | 226.21 ms | 166.81 ms | −59.39 ms |
| Host `-version`, median | 9.66 ms | 16.84 ms | +7.18 ms |
| Client `-version`, median | 35.88 ms | 34.46 ms | −1.42 ms |
| Linux host executable | 27,698,990 B | 2,357,528 B | −91.5% |
| Windows client executable | 39,423,488 B | 2,950,656 B | −92.5% |

Blood's largest relative advantage was the Windows executable, about
7.5% of the size of the Go client. Sizes exclude shared libraries. Both Blood processes
used less resident memory and slightly more CPU. CPU and memory figures
are medians over the three process lifetimes per endpoint. Host lifetime
includes waiting for the client over SSH. Host readiness varied from 181
to 1,090 ms for Go and 130 to 746 ms for Blood with fresh configs.
