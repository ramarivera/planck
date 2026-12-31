#!/usr/bin/env bash
# Install the Blood build of Planck for your user on Linux.
#
#   scripts/install-blood-linux.sh [--prefix DIR] [--systemd] [--arch x86_64|aarch64]
#
# It installs what install-go-linux.sh does for the Go build, under the same
# names. From a source checkout it builds planck-client and planck-host with
# Blood, for this machine. From an unpacked release archive (install.sh next to bin/)
# it copies the programs that came in it. It installs:
#
#   <prefix>/bin/planck-client, planck-host      (default prefix ~/.local)
#   <prefix>/share/applications/planck.desktop
#   <prefix>/share/icons/hicolor/*/apps/planck.png
#   <prefix>/share/planck/fonts/                 the window's typefaces and icons
#   <prefix>/share/doc/planck/                   licences
#   ~/.config/systemd/user/planck-host.service   with --systemd
#
# It never uses sudo. The udev rule that lets planck-host create virtual
# input devices is system-wide, so it only prints how to install it.
set -euo pipefail

prefix="${HOME}/.local"
systemd=0
arch=$(uname -m)

usage() { sed -n '2,/^set -euo/p' "$0" | sed '$d' | sed 's/^# \{0,1\}//'; }
die() { echo "error: $*" >&2; exit 1; }

while [[ $# -gt 0 ]]; do
  case "$1" in
    --prefix) prefix=${2:?--prefix needs a directory}; shift 2 ;;
    --systemd) systemd=1; shift ;;
    --arch) arch=${2:?--arch needs x86_64 or aarch64}; shift 2 ;;
    -h|--help) usage; exit 0 ;;
    *) echo "unknown option: $1" >&2; usage >&2; exit 2 ;;
  esac
done
[[ "$(uname -s)" == Linux ]] || die "this installs for Linux; use install-macos.sh or install-windows.ps1 here"
case "$arch" in
  x86_64|amd64) arch=x86_64 ;;
  aarch64|arm64) arch=aarch64 ;;
  *) die "unsupported architecture $arch (want x86_64 or aarch64)" ;;
esac
[[ "$(uname -m)" == "$arch" ]] || die "this machine is $(uname -m), and the Blood build cannot be made for $arch here"
# Release archives run on any CPU of their kind. A build from source is for AVX2, or for
# ARMv8.2, unless told otherwise.
if [[ "$arch" == x86_64 ]] && ! grep -qw avx2 /proc/cpuinfo; then export BLOOD_CPU=${BLOOD_CPU:-x86-64}; fi
if [[ "$arch" == aarch64 ]] && ! grep -qw asimddp /proc/cpuinfo; then export BLOOD_CPU=${BLOOD_CPU:-generic}; fi
# A line break would introduce another desktop entry or unit directive.
unset CDPATH
[[ "$prefix" != *[[:cntrl:]]* ]] || die "control character in prefix"
mkdir -p -- "$prefix"
# Command substitution would trim a trailing newline in a symlink target.
IFS= read -r -d '' prefix < <(readlink -fz -- "$prefix")
[[ "$prefix" != *[[:cntrl:]]* ]] || die "control character in resolved prefix"

self=$(readlink -f -- "$0")
here=$(dirname -- "$self")
if [[ -f "$here/bin/planck-client" && -f "$here/bin/planck-host" ]]; then
  mode=archive
  src=$here
  [[ -s "$src/licenses/Blood.txt" ]] || die "not a Blood archive: missing licenses/Blood.txt"
  # The archive name can change. Check e_machine in both little-endian ELF files.
  case "$arch" in x86_64) machine=3e00 ;; aarch64) machine=b700 ;; esac
  for program in planck-client planck-host; do
    [[ $(od -An -tx1 -N6 "$src/bin/$program" | tr -d ' ') == 7f454c460201 ]] ||
      die "archive $program is not a 64-bit little-endian ELF binary"
    [[ $(od -An -tx1 -j18 -N2 "$src/bin/$program" | tr -d ' ') == "$machine" ]] ||
      die "archive $program is not for $arch"
  done
  desktop=$src/share/applications/planck.desktop
  icons=$src/share/icons/hicolor
  rules=$src/share/planck/60-planck-uinput.rules
  unit=$src/share/systemd/user/planck-host.service
  # Catch incomplete extractions before replacing either installed program.
  for asset in "$desktop" "$unit" "$rules" "$icons/512x512/apps/planck.png" \
      "$src/share/planck/fonts/PlanckIcons.otf" "$src/share/planck/fonts/Archivo-Regular.ttf" \
      "$src/LICENSE" "$src/THIRD_PARTY_NOTICES.md"; do
    [[ -s "$asset" ]] || die "archive is missing $asset"
  done
else
  mode=checkout
  src=$(cd "$here/.." && pwd)
  desktop=$src/packaging/linux/planck.desktop
  icons=""
  rules=$src/packaging/linux/60-planck-uinput.rules
  unit=$src/packaging/linux/planck-host.service
fi

bin=$prefix/bin
mkdir -p "$bin" "$prefix/share/applications"
# Stage on the destination filesystem without following stale .new symlinks.
stage=$(mktemp -d "$bin/.planck.XXXXXXXX")
trap 'find "$stage" -depth -delete' EXIT

if [[ "$mode" == checkout ]]; then
  command -v blood >/dev/null || die "blood is not installed; install Blood, or use a release archive"
  "$src/scripts/blood-licenses.sh" "$(dirname "$(readlink -f "$(command -v blood)")")" "$stage/licenses"
  echo "==> build planck-client and planck-host (linux/$arch)"
  build=$(mkdir -p "${XDG_CACHE_HOME:-$HOME/.cache}" && mktemp -d "${XDG_CACHE_HOME:-$HOME/.cache}/planck-build.XXXXXX")
  trap 'find "$build" "$stage" -depth -delete' EXIT
  deps=$("$src/scripts/build-blood-deps.sh")
  cp "$deps"/licenses/* "$stage/licenses/"
  PLANCK_DEPS=$deps BLOOD_GUI_SCRATCH=$build PLANCK_HOST_OUT="$stage/planck-host" \
    "$src/scripts/build-blood-gui-linux.sh" "$stage/planck-client"
else
  echo "==> install planck-client and planck-host"
  cp "$src/bin/planck-client" "$stage/planck-client"
  cp "$src/bin/planck-host" "$stage/planck-host"
fi
# A running copy keeps its old file; the rename leaves it alone.
chmod 0755 "$stage/planck-client" "$stage/planck-host"
mv -fT "$stage/planck-client" "$bin/planck-client"
mv -fT "$stage/planck-host" "$bin/planck-host"

echo "==> desktop entry"
# Escape the quoted argument, then escape backslashes for the desktop key file.
client=$(sed 's/["\\$`]/\\&/g; s/\\/\\\\/g; s/%/%%/g' <<< "$bin/planck-client")
launcher=""
# GLib checks the executable exists before expanding %% to a literal percent.
[[ "$bin" != *%* ]] || launcher="/usr/bin/env -- "
icon=planck
case ":${XDG_DATA_HOME:-$HOME/.local/share}:${XDG_DATA_DIRS:-/usr/local/share:/usr/share}:" in
  *":$prefix/share:"*) ;;
  *) icon="${prefix//\\/\\\\}/share/icons/hicolor/512x512/apps/planck.png" ;;
esac
CLIENT="$launcher\"$client\"" ICON="$icon" awk '
  /^Exec=/ { print "Exec=" ENVIRON["CLIENT"]; next }
  /^Icon=/ { print "Icon=" ENVIRON["ICON"]; next }
  { print }
' "$desktop" > "$stage/planck.desktop"
mv -fT "$stage/planck.desktop" "$prefix/share/applications/planck.desktop"

echo "==> icons"
if [[ "$mode" == archive ]]; then
  mkdir -p "$prefix/share/icons"
  cp -r --remove-destination "$icons" "$prefix/share/icons/"
else
  for png in "$src"/assets/png/linux-hicolor/planck-*.png; do
    size=${png##*-}
    size=${size%.png}
    mkdir -p "$prefix/share/icons/hicolor/${size}x${size}/apps"
    cp --remove-destination "$png" "$prefix/share/icons/hicolor/${size}x${size}/apps/planck.png"
  done
fi

echo "==> typefaces"
fonts=$src/assets/fonts
[[ "$mode" != archive ]] || fonts=$src/share/planck/fonts
mkdir -p "$prefix/share/planck/fonts"
cp --remove-destination "$fonts"/*.ttf "$fonts"/*.otf "$prefix/share/planck/fonts/"

echo "==> licences"
doc=$prefix/share/doc/planck
mkdir -p "$doc/licenses"
cp --remove-destination "$src/LICENSE" "$src/THIRD_PARTY_NOTICES.md" "$doc/"
if [[ "$mode" == archive ]]; then
  cp --remove-destination "$src"/licenses/* "$doc/licenses/"
else
  cp --remove-destination "$stage"/licenses/* "$doc/licenses/"
fi

command -v gtk-update-icon-cache >/dev/null && gtk-update-icon-cache -q -t -f "$prefix/share/icons/hicolor" 2>/dev/null || true
command -v update-desktop-database >/dev/null && update-desktop-database -q "$prefix/share/applications" 2>/dev/null || true

if [[ "$systemd" == 1 ]]; then
  echo "==> systemd user service"
  unitdir=${XDG_CONFIG_HOME:-$HOME/.config}/systemd/user
  mkdir -p "$unitdir"
  host=$(sed 's/["\\]/\\&/g; s/%/%%/g' <<< "$bin/planck-host")
  # systemd forbids quotes and backslashes in the executable itself.
  launcher=""
  case "$bin" in *\"*|*\'*|*\\*|*'$'*) launcher=":/usr/bin/env -- " ;; esac
  HOST_CMD="$launcher\"$host\"" awk '
    /^ExecStart=/ { print "ExecStart=" ENVIRON["HOST_CMD"]; next }
    { print }
  ' "$unit" > "$stage/planck-host.service"
  mv -fT "$stage/planck-host.service" "$unitdir/planck-host.service"
  if command -v systemctl >/dev/null && systemctl --user daemon-reload 2>/dev/null; then
    echo "    enable it with: systemctl --user enable --now planck-host"
  else
    echo "    wrote $unitdir/planck-host.service; run systemctl --user daemon-reload when the user manager is available"
  fi
fi

echo "==> installed to $prefix"
missing=$(LC_ALL=C ldd "$bin/planck-client" "$bin/planck-host" 2>&1 | sed -n '/ => not found$/s/^[[:space:]]*//p' | sort -u || true)
if [[ -n "$missing" ]]; then
  echo "warning: Planck cannot start until your system has these (README.txt names the packages):" >&2
  sed 's/^/    /' <<<"$missing" >&2
fi
case ":$PATH:" in
  *":$bin:"*) ;;
  *) echo "    $bin is not on your PATH; add it to run planck-client from a terminal" ;;
esac

if [[ ! -w /dev/uinput ]]; then
  cat <<MSG

planck-host injects keyboard, mouse and gamepad input through /dev/uinput, and
your user cannot write to it yet. As root:

  install -m 0644 $(printf '%q' "$rules") /etc/udev/rules.d/60-planck-uinput.rules
  echo uinput > /etc/modules-load.d/uinput.conf
  modprobe uinput
  udevadm control --reload-rules && udevadm trigger --name-match=uinput

then log in again. Without it the host falls back to X11 XTest (X.Org) or the
RemoteDesktop portal (Wayland), which is less complete. See README.txt.
MSG
fi
