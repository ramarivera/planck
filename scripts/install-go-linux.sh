#!/usr/bin/env bash
# Install Planck for your user on Linux.
#
#   scripts/install-go-linux.sh [--prefix DIR] [--systemd] [--arch x86_64|aarch64]
#
# From a source checkout it builds planck-client and planck-host (pure Go,
# CGO_ENABLED=0). From an unpacked release archive (install.sh next to bin/)
# it copies the programs that came in it. It installs:
#
#   <prefix>/bin/planck-client, planck-host      (default prefix ~/.local)
#   <prefix>/share/applications/planck.desktop
#   <prefix>/share/icons/hicolor/*/apps/planck.png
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
  x86_64|amd64) arch=x86_64; goarch=amd64 ;;
  aarch64|arm64) arch=aarch64; goarch=arm64 ;;
  *) die "unsupported architecture $arch (want x86_64 or aarch64)" ;;
esac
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
  # The archive name can change. Check e_machine in both little-endian ELF files.
  case "$arch" in x86_64) machine=3e00 ;; aarch64) machine=b700 ;; esac
  for program in planck-client planck-host; do
    [[ $(od -An -tx1 -j18 -N2 "$src/bin/$program" | tr -d ' ') == "$machine" ]] ||
      die "archive $program is not for $arch"
  done
  desktop=$src/share/applications/planck.desktop
  icons=$src/share/icons/hicolor
  rules=$src/share/planck/60-planck-uinput.rules
  unit=$src/share/systemd/user/planck-host.service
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
  command -v go >/dev/null || die "go is not installed; install Go, or use a release archive"
  echo "==> build planck-client and planck-host (linux/$goarch)"
  (cd "$src" && CGO_ENABLED=0 GOOS=linux GOARCH=$goarch go build -trimpath -tags mygo_noinspector -o "$stage/planck-client" ./cmd/planck-client \
    && CGO_ENABLED=0 GOOS=linux GOARCH=$goarch go build -trimpath -o "$stage/planck-host" ./cmd/planck-host)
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
