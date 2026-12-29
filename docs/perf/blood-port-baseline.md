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

## Linux to Windows over Tailscale

The [cross-machine comparison](blood-port-comparison.md#linux-to-windows-over-tailscale)
uses the same Go revision as the loopback baseline. Both pairs capture the
same animated X11 screen on Linux and decode on a separate Windows machine.
The built-in synthetic sources advance the pattern differently. Go's Linux
host renders frame `i*8` in BGRA and Blood renders frame `i` in NV12.
Xvfb keeps the motion and source pixels independent of that choice.

### Repeat the paired run

On arch-cachy, run the Linux commands and SSH sessions serially inside
one scoped shell. Keep the lock until both endpoints have stopped. The Bash
commands below use job control to manage Xvfb. Run the PowerShell blocks
in a separate SSH session on Zeph while the Linux shell holds the lock.

```nu
let root = ($nu.home-path | path join dev agentic-scratchpads planck)
mkdir ($root | path join k65-perf)
flock ($root | path join k65-linux.lock) systemd-run --user --scope -p MemoryMax=6G env BLOOD_JOBS=2 bash
```

Build Go from `4b022cd` using Go 1.27.4 and the Blood revision under test
using Blood 0.0.22. Use separate clean source trees and install the executables in
the directories below. The host can cross-compile the Go client. Copy that
executable to the Windows directory before running it.

```bash
# Linux, from the Go tree
bin="$HOME/.local/share/toolbox/planck/k65-perf"
mkdir -p "$bin"
CGO_ENABLED=0 go build -o "$bin/go-host" ./cmd/planck-host
CGO_ENABLED=0 GOOS=windows GOARCH=amd64 go build -o "$bin/go-client.exe" ./cmd/planck-client

# Linux, from the Blood tree
BLOOD_JOBS=2 blood build --release -o "$bin/blood-host" blood/cmd/planck_host
```

On Windows use the x64 MSVC 18 Insiders environment with the
[ngtcp2 and OpenSSL paths](../blood-port/gaps/quic-mtls.md#windows-x64-build).
Keep the OpenSSL DLL directory and `$HOME\.blood\bin` on PATH. The
Windows build used ngtcp2 1.26.0 from `$HOME\.local\share\toolbox\planck`.

```powershell
$env:BLOOD_JOBS = '1'
$env:BLOOD_STD_STORE = "$HOME\.blood\v0.0.22\share\blood\std-store"
$env:BLOOD_SYSROOT = "$env:BLOOD_STD_STORE\sysroot.k2"
$bin = "$HOME\.local\share\toolbox\planck\k65-perf"
New-Item -ItemType Directory -Force $bin | Out-Null
blood build --release -o "$bin\blood-client.exe" blood/cmd/planck_client
```

Start the source once on an unused display. Keep the shell open and run
the hosts there so they inherit the isolated X11 environment.

```bash
umask 077
export DISPLAY=:195 PLANCK_CAPTURE_BACKEND=x11 XDG_SESSION_TYPE=x11
unset WAYLAND_DISPLAY DBUS_SESSION_BUS_ADDRESS
work="$HOME/dev/agentic-scratchpads/planck/k65-perf"
mkdir -p "$work"
export XAUTHORITY="$(mktemp "$work/auth.XXXXXX")"
xauth add :195 . "$(mcookie)"
[[ ! -e /tmp/.X195-lock && ! -S /tmp/.X11-unix/X195 ]] || exit 1
xvfb="$HOME/.local/share/toolbox/planck/xvfb-21.1.26-1.1/usr/bin/Xvfb"
"$xvfb" :195 -screen 0 1920x1080x24 -nolisten tcp -auth "$XAUTHORITY" -noreset &
xpid=$!
for n in {1..100}; do
  xdpyinfo >/dev/null 2>&1 && break
  sleep 0.05
done
kill -0 "$xpid" && xdpyinfo >/dev/null || exit 1
gst-launch-1.0 -q videotestsrc is-live=true pattern=smpte horizontal-speed=4 \
  ! video/x-raw,width=1920,height=1080,framerate=60/1 ! ximagesink sync=true &
gpid=$!
```

Check that the bars are moving on `:195` before starting. Use a fresh
six-digit PIN, a unique host name and empty config directories per run.
Use the same `kind`, `tag` and private PIN at both ends. Select the host
by its discovery name. Passing a MagicDNS hostname directly to `-connect`
can make the Go client request LAN pacing and parity over a Tailscale
connection. Checking only the path name won't catch that difference.
Record both host traces and check the pacing settings in each sender.
The negotiated profile alone doesn't include those settings.

```bash
kind=go
tag="test-$(mcookie)"
addr=$(tailscale ip -4)
cfg=$(mktemp -d "$work/host.XXXXXX")
read -rs -p 'Pairing PIN ' pin
extra=()
if [[ $kind == blood ]]; then extra=(-file-transfer=false); fi
printf 'Discovery name %s\n' "$tag"
PLANCK_TRACE_HOST="$cfg/host.csv" \
bwrap --bind / / --dev-bind /dev /dev --tmpfs "$cfg" --die-with-parent \
  --info-fd 3 -- "$bin/$kind-host" -name "$tag" -listen "$addr:41951" \
  -media-port 41952 -discovery-port 41955 -no-audio -no-input -no-telemetry \
  -mic-device off -clipboard off -pin "$pin" -config "$cfg" \
  -fps 60 -codec hevc -chroma nv12 -bitrate 20000 -bitrate-mbps 20 \
  -slices 1 -vdd off "${extra[@]}" 3>"$cfg/info" >"$cfg/host.log" 2>&1 &
wrapper=$!
while ! grep -q '}' "$cfg/info" 2>/dev/null; do
  kill -0 "$wrapper" || exit 1
  sleep 0.005
done
hpid=$(jq -er '."child-pid"' "$cfg/info")
while [[ ! -f "/proc/$hpid/root$cfg/host.ready" ]]; do
  kill -0 "$hpid" || exit 1
  sleep 0.005
done
exec {tracefd}<"/proc/$hpid/root$cfg"
```

Keep the disposable identity and trace on the private tmpfs so slow
disk writes don't dominate startup or shutdown. The open directory
descriptor retains the trace until you copy it out. The host log and
process metadata stay in the outer directory. Measure normal disk
startup separately.
On Zeph set `$tag` to the printed name and `$pin` to the same PIN.

```powershell
$kind = 'go'
$addr = [Net.Dns]::GetHostAddresses('arch-cachy') |
  Where-Object { $_.AddressFamily -eq 'InterNetwork' -and
    $_.GetAddressBytes()[0] -eq 100 -and ($_.GetAddressBytes()[1] -band 192) -eq 64 } |
  Select-Object -First 1
if (!$addr) { throw 'No Tailscale IPv4 address for the host' }
$cfg = "$HOME\dev\agentic-scratchpads\planck\k65-perf\$([guid]::NewGuid())"
New-Item -ItemType Directory -Force $cfg | Out-Null
$env:PLANCK_TRACE_CLIENT = "$cfg\client.csv"
$fps = 60
& "$bin\$kind-client.exe" -headless -json -discover $tag -path-mode tailscale `
  -discovery-addrs "$($addr.IPAddressToString):41955" -pin $pin `
  -res 1920x1080 -fps $fps -codec hevc -chroma nv12 -bitrate 20000 -bitrate-mbps 20 `
  -slices 1 -vdd off -no-audio -duration 12s -config $cfg > "$cfg\summary.json"
if ($LASTEXITCODE) { throw "Client exited $LASTEXITCODE" }
```

After each client exits, let the host flush the trace and check the
interval from encode completion to the last datagram write for complete
frames. At 1080p60 and 20 Mbps the normal 16-datagram burst is smaller
than most frames. A sub-millisecond median can flag an unpaced burst.
The interval includes FEC and encryption. Verifying packet spacing
requires timestamps for individual datagrams.

```bash
kill -TERM "$hpid"
wait "$wrapper" || exit 1
cp "/proc/$$/fd/$tracefd/host.csv" "$cfg/host.csv"
exec {tracefd}<&-
python3 - "$cfg/host.csv" <<'PY'
import csv, statistics, sys
with open(sys.argv[1]) as file:
    rows = list(csv.DictReader(file))
for start, end in [("present", "acquired"), ("encstart", "encend"), ("encend", "sendend")]:
    ms = [(int(r[end]) - int(r[start])) / 1e6 for r in rows if int(r[end]) and int(r[start])]
    print(start, end, len(ms), statistics.median(ms))
pairs = list(zip(rows, rows[1:]))
assert all(int(b["frame"]) == int(a["frame"]) + 1 for a, b in pairs)
assert all(int(r["present"]) > 0 and int(r["acquired"]) > 0 and
           0 < int(r["encend"]) <= int(r["sendend"]) for r in rows)
print("pairs", len(pairs))
print("early present", sum(int(b["present"]) < int(a["sendend"]) for a, b in pairs))
print("source returned during prior send interval", sum(
    int(a["encend"]) <= int(b["acquired"]) < int(a["sendend"]) for a, b in pairs))
print("present gaps over 12.5 ms", sum(
    int(b["present"]) - int(a["present"]) > 12_500_000 for a, b in pairs))
PY
```

After the last run stop the generator and Xvfb with
`kill "$gpid" "$xpid"`. Keep raw logs, configs and JSON private.

For a 120 fps comparison, set the following mode on the private Xvfb
display after `xdpyinfo` succeeds and before starting GStreamer. The
default Xvfb mode reports 0 Hz, so both hosts fall back to 60 Hz.

```bash
[[ $DISPLAY == :195 ]] && kill -0 "$xpid" || exit 1
xrandr --newmode planck120 369.50 1920 2080 2288 2656 1080 1083 1088 1160 -hsync +vsync
xrandr --addmode screen planck120
xrandr --output screen --mode planck120
xrandr --current | grep -E 'planck120 +119\.93\*' || exit 1
```

Set `framerate=120/1` on the source, pass `-fps 120` to the host and
set `$fps = 120` on the client. Keep the 20 Mbps start and cap.
To isolate the host change, keep one client for all six runs and alternate
hosts in the order old, new, new, old, old, new. Sum the counts for each
host across runs. Only pair consecutive frames within the same host CSV.

The first count compares the next frame's source timestamp (`present`)
with the previous frame's send completion (`sendend`). Blood's X11 source
samples `present` just before requesting the image. Go estimates it by
subtracting the X11 grab duration from the time the source returned.
Other sources can supply a presentation timestamp that predates capture.

For the second count, both hosts record `acquired` when the source returns.
Count returns in the previous frame's interval from `encend` inclusive
to `sendend` exclusive. This interval includes packet preparation and
pacing. The trace can't show when an individual UDP write was in progress.
The gap threshold between consecutive `present` values is 1.5 frame periods
at 120 fps. A virtual display doesn't measure physical refresh or
input-to-photon delay.

Check the negotiated profile on every run. Compare trace bytes to the
client's payload rate and use the entire session duration for throughput.
Earlier Blood builds counted transport overhead in their JSON bitrate.
The client trace records each decoder submission. A decoder can accept
an access unit without returning a picture, for example when it contains
only codec headers. Blood counts these in `frames_no_picture`. Include
their bytes in the payload rate and use only `frames_decoded` for fps.
For clients without this counter, investigate any difference between
trace rows and decoded pictures.

```powershell
$s = Get-Content "$cfg\summary.json" -Raw | ConvertFrom-Json
$p = $s.profile
if ($s.path_kind -ne 'tailscale-direct' -or $p.route -ne 2 -or
    $p.maxDatagram -ne 1152 -or $p.codec -ne 2 -or $p.bitDepth -ne 8 -or
    $p.chroma444 -or $p.slices -ne 1 -or $p.width -ne 1920 -or
    $p.height -ne 1080 -or $p.fps -ne $fps -or !$p.vsync -or
    $p.bitrateKbps -ne 20000 -or $p.maxBitrateKbps -ne 20000 -or
    !$p.fec.adaptive -or $p.fec.minParityPercent -ne 5 -or
    $p.fec.keyframeParityPercent -ne 25 -or $p.fec.criticalParityPercent -ne 30) {
    throw 'Negotiated profile differs'
}
$rows = @(Import-Csv "$cfg\client.csv")
$expected = $s.frames_decoded
if ($s.PSObject.Properties['frames_no_picture']) {
    $expected += $s.frames_no_picture + $s.sink_errors
    if (@($rows | Where-Object err -eq 'true').Count -ne $s.sink_errors) {
        throw 'Trace errors differ from decoder errors'
    }
}
if ($rows.Count -ne $expected) { throw 'Check decoder submissions against the trace' }
$bytes = ($rows | Measure-Object bytes -Sum).Sum
$s.frames_decoded / $s.duration_s
8 * $bytes / 1e6 / $s.duration_s
$s | Select-Object encode_ms, decode_ms, e2e_ms, frames_no_picture, sink_errors, frames_lost, frames_dropped
```

For the comparison, run Go, Blood, Blood, Go, Go, Blood with a new host
and client process each time. Use the same animated display throughout.
Time the host launch until `host.ready` appears, checking every 5 ms.
Time each executable with `-version` once to warm up, then take the
median of ten process launches through exit. Use `stat -c %s` on Linux
and `(Get-Item $exe).Length` on Windows for bytes.

For Linux CPU and peak RSS use `os.wait4` as in
[the Go benchmark](../../scripts/bench-go-linux.sh), adding user and
system seconds and converting `ru_maxrss` from KiB to MiB. On Windows,
launch with `System.Diagnostics.Process.Start`, retain the process handle,
and refresh `PeakWorkingSet64` every 50 ms until exit. Take the largest
observed value in bytes and divide by 1,048,576. Use
`TotalProcessorTime.TotalSeconds` for CPU seconds and
`(ExitTime - StartTime).TotalSeconds` for elapsed seconds. On both systems
report 100 times CPU seconds divided by process lifetime, with one fully
busy core equal to 100%. Exclude Xvfb, GStreamer and SSH processes.
