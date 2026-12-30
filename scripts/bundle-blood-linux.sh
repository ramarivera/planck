#!/usr/bin/env bash
# Build the Linux release tarball of the Blood port in dist/blood/:
# planck-<version>-linux-<arch>.tar.gz with its .sha256. It unpacks to the
# same files as the Go tarball of scripts/bundle-linux.sh, plus licenses/.
#
#   scripts/bundle-blood-linux.sh [--native] [x86_64|aarch64]
#
# It builds for this machine's architecture only: Blood links system
# libraries, so unlike Go it can't cross-build here. The programs are
# compiled in a Debian 12 container (podman, or docker), so that they run with
# an older glibc; README.txt in the tarball names the version. --native
# compiles on this machine instead, and the result may need its glibc.
#
# PLANCK_DIST_DIR changes the output folder. BLOOD_JOBS sets the number of
# compile jobs, and PLANCK_BUILD_MEMORY the container's limit (default 12g).
# PLANCK_OFFICIAL_BUILD and PLANCK_TELEMETRY_APP_ID do what they do in
# scripts/bundle-linux.sh.
set -euo pipefail
cd "$(dirname "$0")/.."
repo=$PWD

native=0
arch=$(uname -m)
host_arch=$arch
while [[ $# -gt 0 ]]; do
  case "$1" in
    --native) native=1 ;;
    x86_64|aarch64) arch=$1 ;;
    -h|--help) sed -n '2,/^set -euo/p' "$0" | sed '$d' | sed 's/^# \{0,1\}//'; exit 0 ;;
    *) echo "usage: $0 [--native] [x86_64|aarch64]" >&2; exit 2 ;;
  esac
  shift
done
die() { echo "error: $*" >&2; exit 1; }
[[ "$(uname -s)" == Linux ]] || die "the Blood port's Linux files can only be built on Linux"
[[ "$arch" == "$host_arch" ]] || die "this machine is $host_arch; build the $arch tarball on an $arch machine"
command -v blood >/dev/null || die "blood is not installed; workspace.blood names the version"

version=$(scripts/version.sh)
commit=$(git rev-parse --short=12 HEAD 2>/dev/null || echo unknown)
build_date=$(date -u +%Y-%m-%dT%H:%M:%SZ)
toolchain=$(dirname "$(readlink -f "$(command -v blood)")")
name="planck-$version-linux-$arch"
dist=${PLANCK_DIST_DIR:-dist/blood}
mkdir -p "$dist"
dist=$(cd "$dist" && pwd -P)
work=$(mktemp -d "$dist/.linux-$arch.XXXXXX")
trap 'rm -rf -- "$work"' EXIT
root="$work/$name"
mkdir -p "$root/bin" "$root/licenses" "$root/share/applications" "$root/share/planck" "$root/share/systemd/user"

echo "==> $name ($commit, $build_date)"
deps_root=${PLANCK_DEPS_ROOT:-"$HOME/.local/share/toolbox/planck"}
mkdir -p "$deps_root" "$work/scratch"
# Fetch the locked packages here, so the container needs no Git credentials.
blood pkg fetch
# BLOOD_NO_RELR: the packed relocations of newer linkers need glibc 2.36.
# BLOOD_CPU: without it Blood compiles for AVX2, or for ARMv8.2, which a Raspberry Pi 4
# lacks. What needs more for speed looks for it at run time.
case "$arch" in x86_64) cpu=x86-64 old=qemu64 ;; *) cpu=generic old=cortex-a53 ;; esac
compile=(env BLOOD_NO_RELR=1 PLANCK_STAMP="$commit $build_date" BLOOD_JOBS="${BLOOD_JOBS:-4}" BLOOD_CPU="$cpu")
# shellcheck disable=SC2016
steps='set -e; PLANCK_DEPS=$(scripts/build-blood-deps.sh); export PLANCK_DEPS
  scripts/build-blood-gui-linux.sh "$1/planck-client"; cp "$PLANCK_DEPS"/licenses/* "$2/"'
# The programs must also start on the oldest CPU of their kind. A container's own
# libraries run there. This machine's may not.
if [[ $native -eq 0 || -e /.dockerenv || -e /run/.containerenv ]]; then
  steps+='
  for run in "planck-host -version" "planck-client -version" "planck-client -headless-smoke"; do
    "qemu-$3" -cpu "$4" "$1/${run% *}" "${run#* }" > /dev/null || { echo "error: $run does not run on a $4 CPU" >&2; exit 1; }
  done; echo "==> both programs start on a $4 CPU"'
fi
if [[ $native -eq 1 ]]; then
  PLANCK_DEPS_ROOT="$deps_root" BLOOD_GUI_SCRATCH="$work/scratch" PLANCK_HOST_OUT="$root/bin/planck-host" \
    "${compile[@]}" bash -c "$steps" bash "$root/bin" "$root/licenses" "$arch" "$old"
else
  engine=$(command -v podman || command -v docker) || die "podman or docker is needed to build for other machines; --native builds without it"
  "$engine" build -q -t planck-blood-build -f packaging/linux/blood-build.Dockerfile packaging/linux >/dev/null
  # Rootless podman maps the container's root to this user; docker needs --user.
  user=()
  [[ "$engine" == *docker ]] && user=(--user "$(id -u):$(id -g)")
  "$engine" run --rm --memory "${PLANCK_BUILD_MEMORY:-12g}" "${user[@]}" \
    -v "$repo:/src" -v "$toolchain:/blood:ro" -v "$deps_root:/deps" -v "$work:/work" -w /src \
    -e PLANCK_TELEMETRY_APP_ID -e PLANCK_OFFICIAL_BUILD \
    -e HOME=/work/scratch -e PATH=/blood:/usr/bin:/bin -e BLOOD_TOOLCHAIN=local -e PLANCK_DEPS_ROOT=/deps \
    -e BLOOD_GUI_SCRATCH=/work/scratch -e PLANCK_HOST_OUT="/work/$name/bin/planck-host" \
    planck-blood-build "${compile[@]}" bash -c "$steps" bash "/work/$name/bin" "/work/$name/licenses" "$arch" "$old"
fi

echo "==> check what the programs load"
# Parts of a Linux desktop that must be the system's own: glibc, the graphics
# and video driver stack, the display server's and the sound server's clients.
system=' libc.so.6 libm.so.6 libgcc_s.so.1 ld-linux-x86-64.so.2 ld-linux-aarch64.so.1
  libEGL.so.1 libGLESv2.so.2 libgbm.so.1 libdrm.so.2 libva.so.2 libva-drm.so.2
  libwayland-client.so.0 libwayland-cursor.so.0 libxkbcommon.so.0 libxcb.so.1 libxcb-randr.so.0
  libxcb-render.so.0 libxcb-shm.so.0 libxcb-xfixes.so.0 libxcb-xinput.so.0
  libfontconfig.so.1 libfreetype.so.6 libharfbuzz.so.0 libdbus-1.so.3 libpulse.so.0 libpipewire-0.3.so.0 '
glibc=0
for program in planck-client planck-host; do
  file="$root/bin/$program"
  dynamic=$(LC_ALL=C readelf -dW "$file")
  if grep -E 'RPATH|RUNPATH' <<<"$dynamic"; then die "$program looks for libraries in a private folder"; fi
  if LC_ALL=C readelf -VW "$file" | grep -q GLIBC_ABI_DT_RELR; then die "$program has packed relocations, which need glibc 2.36"; fi
  while read -r lib; do
    [[ " ${system//$'\n'/ } " == *" $lib "* ]] || die "$program needs $lib, which is not in the tarball"
  done < <(sed -n 's/.*(NEEDED).*\[\(.*\)\]/\1/p' <<<"$dynamic")
  glibc=$( { echo "$glibc"; LC_ALL=C readelf -VW "$file" | grep -o 'GLIBC_[0-9.]*' | cut -d_ -f2; } | sort -V | tail -1)
  [[ "$("$file" -version)" == "$program $version ($commit, $build_date)" ]] || die "$program -version is wrong: $("$file" -version)"
done
echo "    glibc $glibc or later"

cp LICENSE THIRD_PARTY_NOTICES.md "$root/"
scripts/blood-licenses.sh "$toolchain" "$root/licenses"
telemetry='This build sends no telemetry.'
if [[ -n "${PLANCK_TELEMETRY_APP_ID:-}" ]]; then
  telemetry='Planck sends a few anonymous usage signals. Turn them off in Settings, or run\
planck-host -no-telemetry. "Privacy" in the README at the address below lists\
every field.'
fi
sed -e "s/__VERSION__/$version/" -e "s/__ARCH__/$arch/" -e "s/__GLIBC__/$glibc/" -e "s/__TELEMETRY__/$telemetry/" packaging/linux/README-blood.txt > "$root/README.txt"
cp packaging/linux/planck.desktop "$root/share/applications/planck.desktop"
cp packaging/linux/60-planck-uinput.rules "$root/share/planck/60-planck-uinput.rules"
cp packaging/linux/planck-host.service "$root/share/systemd/user/planck-host.service"
cp scripts/install-blood-linux.sh "$root/install.sh"
mkdir -p "$root/share/planck/fonts"
cp assets/fonts/*.ttf assets/fonts/*.otf "$root/share/planck/fonts/"
for png in assets/png/linux-hicolor/planck-*.png; do
  size=${png##*-}
  size=${size%.png}
  mkdir -p "$root/share/icons/hicolor/${size}x${size}/apps"
  cp "$png" "$root/share/icons/hicolor/${size}x${size}/apps/planck.png"
done
tar --no-xattrs --owner=0 --group=0 --numeric-owner -C "$work" -czf "$work/$name.tar.gz" "$name"
(cd "$work" && sha256sum "$name.tar.gz" > "$name.tar.gz.sha256")
mv "$work/$name.tar.gz" "$work/$name.tar.gz.sha256" "$dist/"
/bin/ls -lh "$dist/$name.tar.gz"
