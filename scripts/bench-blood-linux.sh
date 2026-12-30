#!/usr/bin/env bash
# Reproducible Linux benchmark harness for Blood Planck (mirroring scripts/bench-go-linux.sh 1:1).
# Measures binary sizes, startup latency, end-to-end loopback VA-API HEVC
# streaming (1080p60, 1080p120, 1440p120), per-stage latency via planck_trace,
# and host/client CPU and peak RSS via os.wait4.
set -euo pipefail
export LC_ALL=C

REPO_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
OUT="${1:-${HOME}/dev/agentic-scratchpads/planck/blood-bench}"
mkdir -p "${OUT}"

BLOOD_BIN="${BLOOD_BIN:-/home/ramarivera/.blood/bin/blood}"
HOST_BIN="${OUT}/planck-host"
CLIENT_BIN="${OUT}/planck-client"
TRACE_BIN="${OUT}/planck-trace"

(
  cd "${REPO_ROOT}"
  BLOOD_JOBS="${BLOOD_JOBS:-2}" nice -n 15 ionice -c 3 "${BLOOD_BIN}" build --release -o "${HOST_BIN}" blood/cmd/planck_host
  BLOOD_JOBS="${BLOOD_JOBS:-2}" nice -n 15 ionice -c 3 "${BLOOD_BIN}" build --release -o "${CLIENT_BIN}" blood/cmd/planck_client
  BLOOD_JOBS="${BLOOD_JOBS:-2}" nice -n 15 ionice -c 3 "${BLOOD_BIN}" build --release -o "${TRACE_BIN}" blood/cmd/planck_trace
)

COMMIT="$(git -C "${REPO_ROOT}" rev-parse HEAD)"
BLOOD_VER="$("${BLOOD_BIN}" --version)"
echo "=== Blood Benchmark @ ${COMMIT} (${BLOOD_VER}, $(date -Iseconds)) ===" | tee "${OUT}/summary.txt"

HOST_BYTES="$(stat -c %s "${HOST_BIN}")"
CLIENT_BYTES="$(stat -c %s "${CLIENT_BIN}")"
TRACE_BYTES="$(stat -c %s "${TRACE_BIN}")"
printf "binary_size_bytes: planck-host=%d (%.2f MiB), planck-client=%d (%.2f MiB), planck-trace=%d (%.2f MiB)\n" \
  "${HOST_BYTES}" "$(awk "BEGIN{printf \"%.2f\", ${HOST_BYTES}/1048576}")" \
  "${CLIENT_BYTES}" "$(awk "BEGIN{printf \"%.2f\", ${CLIENT_BYTES}/1048576}")" \
  "${TRACE_BYTES}" "$(awk "BEGIN{printf \"%.2f\", ${TRACE_BYTES}/1048576}")" \
  | tee -a "${OUT}/summary.txt"

python3 - "${HOST_BIN}" "${CLIENT_BIN}" "${TRACE_BIN}" "${OUT}" <<'PY' | tee -a "${OUT}/summary.txt"
import json, os, shutil, signal, statistics, subprocess, sys, tempfile, time

host_bin, client_bin, trace_bin, out_dir = sys.argv[1:5]

def bench_version(bin_path, runs=10):
    subprocess.run([bin_path, "-version"], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, check=True)
    times = []
    for _ in range(runs):
        t0 = time.perf_counter_ns()
        subprocess.run([bin_path, "-version"], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, check=True)
        times.append((time.perf_counter_ns() - t0) / 1e6)
    return statistics.median(times), min(times), max(times)

hv = bench_version(host_bin)
cv = bench_version(client_bin)
print(f"startup_version_ms: planck-host p50={hv[0]:.2f} (min={hv[1]:.2f}, max={hv[2]:.2f}), planck-client p50={cv[0]:.2f} (min={cv[1]:.2f}, max={cv[2]:.2f})")

cfg_warm = tempfile.mkdtemp(prefix="planck-warm-", dir=out_dir)
ready_cold = None
ready_warm = []
for i in range(6):
    cfg = tempfile.mkdtemp(prefix="planck-cold-", dir=out_dir) if i == 0 else cfg_warm
    ready_file = os.path.join(cfg, "host.ready")
    if os.path.exists(ready_file):
        os.remove(ready_file)
    t0 = time.perf_counter_ns()
    p = subprocess.Popen(
        [host_bin, "-synth", "-no-tailscale", "-clipboard", "off", "-width", "1920", "-height", "1080", "-fps", "60",
         "-listen", "127.0.0.1:41390", "-media-port", "41391", "-discovery-port", "0",
         "-no-audio", "-no-input", "-mic-device", "off", "-no-telemetry", "-pin", "123456", "-config", cfg],
        stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL
    )
    deadline = time.perf_counter() + 30.0
    while not os.path.exists(ready_file):
        if p.poll() is not None:
            raise RuntimeError(f"planck-host exited early with {p.returncode}")
        if time.perf_counter() > deadline:
            p.kill()
            raise RuntimeError("timed out waiting for host.ready")
        time.sleep(0.001)
    dt_ms = (time.perf_counter_ns() - t0) / 1e6
    p.send_signal(signal.SIGINT)
    try:
        p.wait(timeout=5)
    except subprocess.TimeoutExpired:
        p.kill()
        p.wait()
    if p.returncode != 0:
        raise RuntimeError(f"planck-host SIGINT exit code {p.returncode}, want 0")
    if os.path.exists(ready_file):
        raise RuntimeError("host.ready was not removed after SIGINT")
    if i == 0:
        ready_cold = dt_ms
        shutil.rmtree(cfg, ignore_errors=True)
    else:
        ready_warm.append(dt_ms)
shutil.rmtree(cfg_warm, ignore_errors=True)
print(f"startup_host_ready_ms: cold={ready_cold:.2f}, warm_p50={statistics.median(ready_warm):.2f} (min={min(ready_warm):.2f}, max={max(ready_warm):.2f})")

def wait4_proc(proc):
    _, status, ru = os.wait4(proc.pid, 0)
    proc.returncode = os.waitstatus_to_exitcode(status)
    return ru

scenarios = [
    ("1080p60-hevc",  1920, 1080,  60, 20000, "12s", 41310, 41311),
    ("1080p120-hevc", 1920, 1080, 120, 50000, "12s", 41320, 41321),
    ("1440p120-hevc", 2560, 1440, 120, 80000, "12s", 41330, 41331),
]

results = []
for label, w, h, fps, kbps, dur, qport, mport in scenarios:
    print(f"\n--- Scenario: {label} ({w}x{h}@{fps}, {kbps} kbps, {dur}) ---", flush=True)
    hcfg = os.path.join(out_dir, f"cfg-host-{label}")
    ccfg = os.path.join(out_dir, f"cfg-client-{label}")
    shutil.rmtree(hcfg, ignore_errors=True)
    shutil.rmtree(ccfg, ignore_errors=True)
    os.makedirs(hcfg); os.makedirs(ccfg)

    htrace = os.path.join(out_dir, f"host-{label}.csv")
    ctrace = os.path.join(out_dir, f"client-{label}.csv")
    cjson = os.path.join(out_dir, f"client-{label}.json")
    hlog = os.path.join(out_dir, f"host-{label}.log")
    clog = os.path.join(out_dir, f"client-{label}.log")

    henv = os.environ.copy()
    henv["PLANCK_TRACE_HOST"] = htrace
    h_t0 = time.perf_counter()
    with open(hlog, "wb") as hf:
        hp = subprocess.Popen(
            [host_bin, "-synth", "-no-tailscale", "-clipboard", "off", "-width", str(w), "-height", str(h), "-fps", str(fps),
             "-codec", "hevc", "-chroma", "nv12", "-bitrate", str(kbps),
             "-listen", f"127.0.0.1:{qport}", "-media-port", str(mport), "-discovery-port", "0",
             "-no-audio", "-no-input", "-mic-device", "off", "-no-telemetry", "-pin", "123456", "-config", hcfg],
            stdout=hf, stderr=subprocess.STDOUT, env=henv
        )
    ready_file = os.path.join(hcfg, "host.ready")
    deadline = time.perf_counter() + 30.0
    while not os.path.exists(ready_file):
        if hp.poll() is not None:
            raise RuntimeError(f"host exited early ({hp.returncode}):\n" + open(hlog).read())
        if time.perf_counter() > deadline:
            hp.kill()
            raise RuntimeError("host.ready timeout")
        time.sleep(0.05)

    cenv = os.environ.copy()
    cenv["PLANCK_TRACE_CLIENT"] = ctrace
    c_t0 = time.perf_counter()
    with open(cjson, "wb") as cf_out, open(clog, "wb") as cf_err:
        cp = subprocess.Popen(
            [client_bin, "-headless", "-no-tailscale", "-clipboard", "off", "-json",
             "-connect", f"127.0.0.1:{qport}", "-pin", "123456",
             "-codec", "hevc", "-chroma", "nv12", "-fps", str(fps), "-bitrate", str(kbps),
             "-duration", dur, "-no-audio", "-config", ccfg],
            stdout=cf_out, stderr=cf_err, env=cenv
        )
        c_ru = wait4_proc(cp)
    c_wall = time.perf_counter() - c_t0

    hp.send_signal(signal.SIGINT)
    h_ru = wait4_proc(hp)
    h_wall = time.perf_counter() - h_t0

    if cp.returncode != 0:
        raise RuntimeError(f"client failed (rc={cp.returncode}):\n" + open(clog).read())
    if hp.returncode != 0:
        raise RuntimeError(f"host failed on SIGINT (rc={hp.returncode}):\n" + open(hlog).read())

    data = json.load(open(cjson))
    h_cpu = 100.0 * (h_ru.ru_utime + h_ru.ru_stime) / max(h_wall, 1e-6)
    c_cpu = 100.0 * (c_ru.ru_utime + c_ru.ru_stime) / max(c_wall, 1e-6)
    print(
        f"summary: {data.get('codec')} {data.get('width')}x{data.get('height')} "
        f"fps={data.get('fps',0):.1f} decoded={data.get('frames_decoded')} "
        f"lost={data.get('frames_lost')} dropped={data.get('frames_dropped')} "
        f"bitrate={data.get('bitrate_mbps',0):.1f}Mbps "
        f"encode_ms={data['encode_ms']['p50']:.2f}/{data['encode_ms']['p95']:.2f}/{data['encode_ms']['p99']:.2f} "
        f"decode_ms={data['decode_ms']['p50']:.2f}/{data['decode_ms']['p95']:.2f}/{data['decode_ms']['p99']:.2f} "
        f"e2e_ms={data['e2e_ms']['p50']:.2f}/{data['e2e_ms']['p95']:.2f}/{data['e2e_ms']['p99']:.2f}"
    )
    print(
        f"resources: host cpu={h_cpu:.1f}% maxrss={h_ru.ru_maxrss/1024:.1f}MiB | "
        f"client cpu={c_cpu:.1f}% maxrss={c_ru.ru_maxrss/1024:.1f}MiB"
    )
    if os.path.exists(htrace) and os.path.exists(ctrace):
        tr = subprocess.run([trace_bin, "-host", htrace, "-client", ctrace, "-skip", "60", "-label", label],
                            capture_output=True, text=True, check=False)
        if tr.stdout:
            print(tr.stdout.strip())
    results.append({
        "label": label, "client": data,
        "host_cpu_pct": round(h_cpu, 1), "host_maxrss_mib": round(h_ru.ru_maxrss / 1024.0, 1),
        "client_cpu_pct": round(c_cpu, 1), "client_maxrss_mib": round(c_ru.ru_maxrss / 1024.0, 1),
    })

json.dump(results, open(os.path.join(out_dir, "all-results.json"), "w"), indent=2)
PY
