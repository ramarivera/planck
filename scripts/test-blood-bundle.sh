#!/usr/bin/env bash
# Check a finished Blood bundle: archive layout, ELF/glibc checks (Linux),
# isolated install.sh desktop/systemd verification (Linux archives on matching
# arch), versions, the headless window check, and a short stream from its host
# to its client over 127.0.0.1.
#
#   scripts/test-blood-bundle.sh <tarball | unpacked archive | bin folder> [codec]
#
# PLANCK_MAX_GLIBC sets the maximum allowed glibc version for Linux archives
# (default 2.36; set to 0 to skip the ceiling check for --native builds).
#
# The host streams a generated picture. Nothing here opens a window, sends
# telemetry, announces a host, or uses the real configuration, clipboard,
# sound, input devices, or user systemd manager.
set -euo pipefail
unset CDPATH

target=${1:?usage: $0 <tarball | unpacked archive | bin folder> [codec]}
codec=${2:-hevc}
die() { echo "error: $*" >&2; exit 1; }

work=$(mktemp -d "${TMPDIR:-/tmp}/planck-bundle-test.XXXXXX")
host=""
stop_host() {
  [[ -z "$host" ]] || { kill -INT "$host" 2>/dev/null || true; wait "$host" || true; }
  host=""
}
trap 'stop_host; [[ -d "${work:-}" ]] && find "$work" -depth -delete' EXIT
mkdir -p "$work/home/.config" "$work/home/.local/share" "$work/home/.cache" "$work/host" "$work/client"
export HOME="$work/home"
export XDG_CONFIG_HOME="$work/home/.config"
export XDG_DATA_HOME="$work/home/.local/share"
export XDG_CACHE_HOME="$work/home/.cache"
unset DISPLAY WAYLAND_DISPLAY DBUS_SESSION_BUS_ADDRESS PULSE_SERVER XDG_RUNTIME_DIR SYSTEMD_BUS_ADDRESS

archive_root=""
archive_version=""
archive_arch=""
bin=""

parse_archive_name() {
  local base=$1
  if [[ "$base" =~ ^planck-([0-9]+\.[0-9]+\.[0-9]+[^/]*)-linux-(x86_64|aarch64)$ ]]; then
    archive_version=${BASH_REMATCH[1]}
    archive_arch=${BASH_REMATCH[2]}
  fi
}

if [[ -f "$target" ]]; then
  [[ "$target" == *.tar.gz ]] || die "expected a .tar.gz archive or a directory, got $target"
  tar_dir=$(cd -- "$(dirname -- "$target")" && pwd -P)
  tar_file=$(basename -- "$target")
  stem=${tar_file%.tar.gz}
  parse_archive_name "$stem"
  if [[ -f "$tar_dir/$tar_file.sha256" ]]; then
    want_sha=""
    while IFS= read -r line || [[ -n "$line" ]]; do
      line=${line%$'\r'}
      [[ -n "$line" ]] || continue
      if [[ "$line" =~ ^([0-9A-Fa-f]{64})[[:space:]]+\*?(.+)$ ]]; then
        h=$(printf '%s' "${BASH_REMATCH[1]}" | tr '[:upper:]' '[:lower:]')
        f=${BASH_REMATCH[2]}
        if [[ "$f" == "$tar_file" || "$f" == "./$tar_file" ]]; then
          [[ -z "$want_sha" || "$want_sha" == "$h" ]] || die "conflicting SHA-256 entries for $tar_file in $tar_file.sha256"
          want_sha=$h
        fi
      fi
    done < "$tar_dir/$tar_file.sha256"
    [[ -n "$want_sha" ]] || die "$tar_file.sha256 has no SHA-256 entry for $tar_file"
    if command -v sha256sum >/dev/null; then
      got_sha=$(sha256sum "$tar_dir/$tar_file" | awk '{print tolower($1)}')
    else
      got_sha=$(shasum -a 256 "$tar_dir/$tar_file" | awk '{print tolower($1)}')
    fi
    [[ "$got_sha" == "$want_sha" ]] || die "SHA-256 mismatch for $tar_file (got $got_sha, want $want_sha)"
    echo "ok: $tar_file matches its .sha256"
  fi
  entry_count=0
  while IFS= read -r entry; do
    [[ -n "$entry" ]] || continue
    entry_count=$((entry_count + 1))
    case "$entry" in
      /*|..|../*|*/..|*/../*) die "unsafe path in archive: $entry" ;;
      "$stem"|"$stem"/*) ;;
      *) die "unexpected top-level archive entry (expected $stem/): $entry" ;;
    esac
  done < <(tar -tzf "$tar_dir/$tar_file")
  [[ $entry_count -gt 0 ]] || die "archive is empty: $tar_file"
  mkdir -p "$work/unpack"
  tar -xzf "$tar_dir/$tar_file" -C "$work/unpack"
  archive_root="$work/unpack/$stem"
  [[ -d "$archive_root" ]] || die "archive did not unpack $stem/"
  bin="$archive_root/bin"
elif [[ -d "$target" ]]; then
  dir=$(cd -- "$target" && pwd -P)
  if [[ -f "$dir/bin/planck-client" && -f "$dir/bin/planck-host" ]]; then
    archive_root=$dir
    bin="$dir/bin"
    parse_archive_name "$(basename -- "$archive_root")"
  elif [[ -f "$dir/planck-client" && -f "$dir/planck-host" ]]; then
    bin=$dir
    parent=$(cd -- "$dir/.." && pwd -P)
    if [[ -f "$parent/install.sh" && -f "$parent/README.txt" ]]; then
      archive_root=$parent
      parse_archive_name "$(basename -- "$archive_root")"
    fi
  else
    die "directory does not contain planck-client and planck-host: $target"
  fi
else
  die "not found: $target"
fi

[[ -f "$bin/planck-client" && -f "$bin/planck-host" ]] || die "missing planck-client or planck-host in $bin"
[[ -x "$bin/planck-client" && -x "$bin/planck-host" ]] || die "planck-client or planck-host is not executable in $bin"

if [[ -n "$archive_root" ]]; then
  for req in \
    bin/planck-client \
    bin/planck-host \
    install.sh \
    README.txt \
    LICENSE \
    THIRD_PARTY_NOTICES.md \
    share/applications/planck.desktop \
    share/systemd/user/planck-host.service \
    share/planck/60-planck-uinput.rules
  do
    [[ -s "$archive_root/$req" ]] || die "archive is missing $req"
  done
  [[ -x "$archive_root/install.sh" ]] || die "archive install.sh is not executable"

  for font in \
    Archivo-ExpandedSemiBold.ttf \
    Archivo-Medium.ttf \
    Archivo-Regular.ttf \
    Archivo-SemiBold.ttf \
    MartianMono-SemiCondensed.ttf \
    MartianMono-SemiCondensedMedium.ttf \
    PlanckIcons.otf
  do
    [[ -s "$archive_root/share/planck/fonts/$font" ]] || die "archive is missing font share/planck/fonts/$font"
  done

  for size in 16 24 32 48 64 128 256 512; do
    [[ -s "$archive_root/share/icons/hicolor/${size}x${size}/apps/planck.png" ]] ||
      die "archive is missing icon share/icons/hicolor/${size}x${size}/apps/planck.png"
  done

  for lic in \
    Blood.txt \
    Blood-third-party-notices.md \
    Blood-Unicode.txt \
    MyGo.txt \
    Archivo-font.txt \
    Martian-Mono-font.txt \
    wayland-protocols.txt
  do
    [[ -s "$archive_root/licenses/$lic" ]] || die "archive is missing licenses/$lic"
  done
  for pattern in 'OpenSSL-*.txt' 'ngtcp2-*.txt' 'Opus-*.txt' 'wgpu-native-*.txt'; do
    matched=0
    for f in "$archive_root/licenses/"$pattern; do
      [[ -s "$f" ]] && matched=1 && break
    done
    [[ $matched -eq 1 ]] || die "archive is missing licenses/$pattern"
  done

  if grep -qE '__(VERSION|ARCH|GLIBC|TELEMETRY)__' "$archive_root/README.txt"; then
    die "README.txt contains an unexpanded placeholder"
  fi
  if [[ -n "$archive_version" && -n "$archive_arch" ]]; then
    head_line=$(head -n 1 "$archive_root/README.txt")
    [[ "$head_line" == "Planck $archive_version for Linux ($archive_arch), Blood build" ]] ||
      die "README.txt header mismatch: got '$head_line'"
  fi
  if command -v desktop-file-validate >/dev/null; then
    desktop-file-validate "$archive_root/share/applications/planck.desktop" >/dev/null ||
      die "share/applications/planck.desktop failed desktop-file-validate"
  fi
  echo "ok: archive layout, fonts, icons, and licences"
fi

bin_arch=""
if [[ $(od -An -tx1 -N4 "$bin/planck-client" | tr -d ' \n') == "7f454c46" ]]; then
  system=' libc.so.6 libm.so.6 libgcc_s.so.1 ld-linux-x86-64.so.2 ld-linux-aarch64.so.1
    libEGL.so.1 libGLESv2.so.2 libgbm.so.1 libdrm.so.2 libva.so.2 libva-drm.so.2
    libwayland-client.so.0 libwayland-cursor.so.0 libxkbcommon.so.0 libxcb.so.1 libxcb-randr.so.0
    libxcb-render.so.0 libxcb-shm.so.0 libxcb-xfixes.so.0 libxcb-xinput.so.0
    libfontconfig.so.1 libfreetype.so.6 libharfbuzz.so.0 libdbus-1.so.3 libpulse.so.0 libpipewire-0.3.so.0 '
  glibc=""
  for program in planck-client planck-host; do
    file="$bin/$program"
    [[ $(od -An -tx1 -N6 "$file" | tr -d ' \n') == "7f454c460201" ]] || die "$program is not a 64-bit little-endian ELF binary"
    machine=$(od -An -tx1 -j18 -N2 "$file" | tr -d ' \n')
    case "$machine" in
      3e00) prog_arch=x86_64 ;;
      b700) prog_arch=aarch64 ;;
      *) die "$program has unsupported ELF machine 0x$machine" ;;
    esac
    if [[ -n "$archive_arch" && "$prog_arch" != "$archive_arch" ]]; then
      die "$program is $prog_arch, expected $archive_arch"
    fi
    if [[ -n "$bin_arch" && "$prog_arch" != "$bin_arch" ]]; then
      die "mismatched architectures: planck-client is $bin_arch, $program is $prog_arch"
    fi
    bin_arch=$prog_arch

    if command -v readelf >/dev/null; then
      dynamic=$(LC_ALL=C readelf -dW "$file")
      if grep -qE '\((RPATH|RUNPATH)\)' <<<"$dynamic"; then
        die "$program has RPATH/RUNPATH"
      fi
      if LC_ALL=C readelf -VW "$file" | grep -q GLIBC_ABI_DT_RELR || grep -qE '\((RELR|RELRSZ|RELRENT)\)' <<<"$dynamic"; then
        die "$program has packed relocations (DT_RELR / GLIBC_ABI_DT_RELR)"
      fi
      needed_count=0
      has_libc=0
      while IFS= read -r lib; do
        [[ -n "$lib" ]] || continue
        needed_count=$((needed_count + 1))
        [[ "$lib" == "libc.so.6" ]] && has_libc=1
        [[ " ${system//$'\n'/ } " == *" $lib "* ]] || die "$program needs unexpected library $lib"
      done < <(sed -n 's/.*(NEEDED).*\[\(.*\)\]/\1/p' <<<"$dynamic")
      [[ $needed_count -gt 0 && $has_libc -eq 1 ]] || die "could not read dynamic libraries of $program"
      prog_glibc=$(LC_ALL=C readelf -VW "$file" | grep -oE 'GLIBC_[0-9]+(\.[0-9]+)+' | cut -d_ -f2 | sort -V | tail -1 || true)
      [[ -n "$prog_glibc" ]] || die "could not determine minimum glibc version of $program"
      glibc=$(printf '%s\n%s\n' "${glibc:-0}" "$prog_glibc" | sort -V | tail -1)
    fi
  done

  if [[ -n "$glibc" ]]; then
    if [[ -n "$archive_root" && -f "$archive_root/README.txt" ]]; then
      grep -qF "glibc $glibc or later" "$archive_root/README.txt" ||
        die "README.txt does not match binary glibc floor (glibc $glibc or later)"
    fi
    max_glibc=${PLANCK_MAX_GLIBC:-}
    if [[ -z "$max_glibc" && -n "$archive_root" ]]; then
      max_glibc=2.36
    fi
    if [[ -n "$max_glibc" && "$max_glibc" != "0" ]]; then
      highest=$(printf '%s\n%s\n' "$glibc" "$max_glibc" | sort -V | tail -1)
      [[ "$highest" == "$max_glibc" ]] || die "binaries require glibc $glibc, exceeding floor $max_glibc"
    fi
    echo "ok: ELF ($bin_arch), dynamic dependencies, no RPATH/DT_RELR, glibc $glibc"
  else
    echo "ok: ELF ($bin_arch)"
  fi

  host_arch=$(uname -m)
  [[ "$host_arch" == arm64 && "$(uname -s)" == Linux ]] && host_arch=aarch64
  if [[ "$(uname -s)" != Linux || "$bin_arch" != "$host_arch" ]]; then
    if [[ -n "$archive_arch" && "$bin_arch" == "$archive_arch" ]]; then
      echo "note: skipping runtime and install checks for $bin_arch archive on $(uname -s)/$host_arch host"
      exit 0
    fi
    die "binaries are $bin_arch ELF, cannot execute on $(uname -s)/$host_arch host"
  fi
fi

if [[ -n "$archive_root" && "$(uname -s)" == Linux ]]; then
  prefix="$work/prefix"
  "$archive_root/install.sh" --prefix "$prefix" --systemd >/dev/null
  [[ -x "$prefix/bin/planck-client" && -x "$prefix/bin/planck-host" ]] || die "install.sh did not install executable binaries"
  [[ -s "$prefix/share/applications/planck.desktop" ]] || die "install.sh did not install planck.desktop"
  grep -qF "$prefix/bin/planck-client" "$prefix/share/applications/planck.desktop" ||
    die "installed planck.desktop does not point to $prefix/bin/planck-client"
  if command -v desktop-file-validate >/dev/null; then
    desktop-file-validate "$prefix/share/applications/planck.desktop" >/dev/null ||
      die "installed planck.desktop failed desktop-file-validate"
  fi
  [[ -s "$prefix/share/icons/hicolor/512x512/apps/planck.png" ]] || die "install.sh did not install hicolor icons"
  [[ -s "$prefix/share/planck/fonts/PlanckIcons.otf" ]] || die "install.sh did not install fonts"
  [[ -s "$prefix/share/doc/planck/LICENSE" && -s "$prefix/share/doc/planck/THIRD_PARTY_NOTICES.md" && -s "$prefix/share/doc/planck/licenses/Blood.txt" ]] ||
    die "install.sh did not install licences"
  unit="$XDG_CONFIG_HOME/systemd/user/planck-host.service"
  [[ -s "$unit" ]] || die "install.sh --systemd did not install planck-host.service"
  grep -qF "$prefix/bin/planck-host" "$unit" || die "installed planck-host.service does not point to $prefix/bin/planck-host"
  if command -v systemd-analyze >/dev/null; then
    systemd-analyze verify "$unit" >/dev/null 2>&1 || die "installed planck-host.service failed systemd-analyze verify"
  fi
  installed_smoke=$("$prefix/bin/planck-client" -headless-smoke)
  [[ "$installed_smoke" == '{"ok":true,'* && "$installed_smoke" == *'"typefaces":true'* ]] ||
    die "installed planck-client -headless-smoke failed: $installed_smoke"
  echo "ok: isolated install.sh --prefix --systemd, desktop entry, and systemd unit"
fi

client_version=$("$bin/planck-client" -version)
host_version=$("$bin/planck-host" -version)
echo "$client_version"
echo "$host_version"
[[ "$client_version" =~ ^planck-client\ [0-9]+\.[0-9]+\.[0-9]+[^\ ]*\ \([^\)]+\)$ ]] || die "unexpected client -version: $client_version"
[[ "${client_version#planck-client }" == "${host_version#planck-host }" ]] || die "client and host -version do not match"
if [[ -n "$archive_version" ]]; then
  [[ "$client_version" == "planck-client $archive_version ("* ]] ||
    die "binary version '$client_version' does not match archive version $archive_version"
fi

smoke=$("$bin/planck-client" -headless-smoke)
echo "$smoke"
[[ "$smoke" == '{"ok":true,'* ]] || die "headless-smoke failed: $smoke"
[[ "$smoke" == *'"typefaces":true'* ]] || die "the bundle has no typefaces"

port=$((42000 + RANDOM % 8000))
pin=$(printf '%06d' $(((RANDOM * 32768 + RANDOM) % 1000000)))
: > "$work/client.log"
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
[[ ! -e "$work/host/host.ready" ]] || die "planck-host left host.ready behind on exit"
tr -d '\n' < "$work/client.json"
echo
frames=$(tr -d '\n ' < "$work/client.json" | grep -oiE '"(frames_?decoded|decoded_?frames|frames)":[0-9]+' | head -1 | cut -d: -f2)
[[ "${frames:-0}" -ge 200 ]] || die "only ${frames:-0} pictures arrived in 5 s"
echo "ok: $frames pictures in 5 s"
