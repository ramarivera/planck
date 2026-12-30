#!/usr/bin/env bash
# Check a finished Blood bundle: versions, the headless window check, and a
# short stream from its host to its client over 127.0.0.1.
#
#   scripts/test-blood-bundle.sh <folder with planck-client and planck-host> [codec]
#
# The host streams a generated picture. Nothing here opens a window, sends
# telemetry, announces a host, or uses the real configuration, clipboard,
# sound or input devices.
set -euo pipefail
bin=$(cd "${1:?usage: $0 <folder with planck-client and planck-host> [codec]}" && pwd -P)
codec=${2:-hevc}
work=$(mktemp -d "${TMPDIR:-/tmp}/planck-bundle-test.XXXXXX")
host=""
stop_host() {
  [[ -z "$host" ]] || { kill -INT "$host" 2>/dev/null || true; wait "$host" || true; }
  host=""
}
trap 'stop_host; rm -rf -- "$work"' EXIT
mkdir "$work/home" "$work/host" "$work/client"
export HOME="$work/home" XDG_CONFIG_HOME="$work/home/.config"
unset DISPLAY WAYLAND_DISPLAY DBUS_SESSION_BUS_ADDRESS PULSE_SERVER

client_version=$("$bin/planck-client" -version)
host_version=$("$bin/planck-host" -version)
echo "$client_version"
echo "$host_version"
[[ "$client_version" =~ ^planck-client\ [0-9]+\.[0-9]+\.[0-9]+[^\ ]*\ \([^\)]+\)$ ]]
[[ "${client_version#planck-client }" == "${host_version#planck-host }" ]]

smoke=$("$bin/planck-client" -headless-smoke)
echo "$smoke"
[[ "$smoke" == '{"ok":true,'* ]]
[[ "$smoke" == *'"typefaces":true'* ]] || { echo "error: the bundle has no typefaces" >&2; exit 1; }

port=$((42000 + RANDOM % 8000))
pin=$(printf '%06d' $((RANDOM * 32768 % 1000000 + RANDOM % 30)))
"$bin/planck-host" -synth -width 1280 -height 720 -fps 60 -codec "$codec" -listen "127.0.0.1:$port" \
  -media-port $((port + 1)) -discovery-port 0 -no-audio -no-input -no-tailscale -mic-device off -no-telemetry -clipboard off -pin "$pin" \
  -config "$work/host" > "$work/host.log" 2>&1 &
host=$!
for _ in $(seq 1 100); do
  [[ -e "$work/host/host.ready" ]] && break
  kill -0 "$host" 2>/dev/null || break
  sleep 0.1
done
status=0
[[ -e "$work/host/host.ready" ]] &&
  "$bin/planck-client" -headless -no-tailscale -clipboard off -json -connect "127.0.0.1:$port" -pin "$pin" -codec "$codec" -no-audio \
    -duration 5s -config "$work/client" > "$work/client.json" 2> "$work/client.log" || status=$?
stop_host
if [[ $status -ne 0 || ! -s "$work/client.json" ]]; then
  echo "error: the stream failed" >&2
  sed "s/$pin/<pin>/g" "$work/host.log" "$work/client.log" >&2
  exit 1
fi
tr -d '\n' < "$work/client.json"
echo
frames=$(tr -d '\n ' < "$work/client.json" | grep -oiE '"(frames_?decoded|decoded_?frames|frames)":[0-9]+' | head -1 | cut -d: -f2)
[[ "${frames:-0}" -ge 200 ]] || { echo "error: only ${frames:-0} pictures arrived in 5 s" >&2; exit 1; }
echo "ok: $frames pictures in 5 s"
