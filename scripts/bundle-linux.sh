#!/usr/bin/env bash
# Build the Linux release tarballs in ${PLANCK_DIST_DIR:-dist}/:
# planck-<version>-linux-<x86_64|aarch64>.tar.gz, each with its .sha256.
#
#   scripts/bundle-linux.sh [x86_64|aarch64 ...]
#
# With no argument it builds both. The binaries are pure Go
# (CGO_ENABLED=0), so any host can cross-build them.
set -euo pipefail
umask 022
cd "$(dirname "$0")/.."
export CGO_ENABLED=0

arches=()
while [[ $# -gt 0 ]]; do
  case "$1" in
    x86_64|aarch64) arches+=("$1") ;;
    -h|--help) sed -n '2,/^set -euo/p' "$0" | sed '$d' | sed 's/^# \{0,1\}//'; exit 0 ;;
    *) echo "error: unknown arch $1 (want x86_64 or aarch64)" >&2; exit 2 ;;
  esac
  shift
done
[[ ${#arches[@]} -gt 0 ]] || arches=(x86_64 aarch64)
version=$(scripts/version.sh)
commit=$(git rev-parse --short=12 HEAD 2>/dev/null || echo unknown)
build_date=$(date -u +%Y-%m-%dT%H:%M:%SZ)
pkg=github.com/planckdotgg/planck/internal/version
ldflags="-s -w -X $pkg.Commit=$commit -X $pkg.BuildDate=$build_date"
# A release (PLANCK_OFFICIAL_BUILD=1, set by the Release workflow) sends its
# telemetry as a release, not as test signals. PLANCK_TELEMETRY_APP_ID is the
# TelemetryDeck App ID of the official app (internal/telemetry); without it
# the build sends no telemetry.
if [[ "${PLANCK_OFFICIAL_BUILD:-}" == 1 ]]; then
  ldflags+=" -X $pkg.OfficialBuild=1"
fi
if [[ -n "${PLANCK_TELEMETRY_APP_ID:-}" ]]; then
  ldflags+=" -X github.com/planckdotgg/planck/internal/telemetry.DefaultAppID=$PLANCK_TELEMETRY_APP_ID"
fi
sha256() { if command -v sha256sum >/dev/null; then sha256sum "$@"; else shasum -a 256 "$@"; fi; }

dist=${PLANCK_DIST_DIR:-dist}
mkdir -p "$dist"
dist=$(cd "$dist" && pwd -P)
work=$(mktemp -d "$dist/.linux.XXXXXX")
trap '[[ -d "${work:-}" ]] && find "$work" -depth -delete' EXIT

tar_flags=(--no-xattrs)
if tar --version 2>/dev/null | grep -qi 'GNU tar'; then
  tar_flags=(--sort=name --no-xattrs --owner=0 --group=0 --numeric-owner)
fi

for arch in "${arches[@]}"; do
  case "$arch" in
    x86_64) goarch=amd64; machine=3e00 ;;
    aarch64) goarch=arm64; machine=b700 ;;
  esac
  name="planck-$version-linux-$arch"
  stage="$work/$arch"
  root="$stage/$name"
  echo "==> $name"
  mkdir -p "$root/bin" "$root/share/applications" "$root/share/planck" "$root/share/systemd/user"
  GOOS=linux GOARCH=$goarch go build -trimpath -tags mygo_noinspector -ldflags="$ldflags" -o "$root/bin/planck-client" ./cmd/planck-client
  GOOS=linux GOARCH=$goarch go build -trimpath -ldflags="$ldflags" -o "$root/bin/planck-host" ./cmd/planck-host
  for program in planck-client planck-host; do
    file="$root/bin/$program"
    [[ $(od -An -tx1 -N6 "$file" | tr -d ' \n') == "7f454c460201" ]] || { echo "error: $program is not a 64-bit little-endian ELF binary" >&2; exit 1; }
    [[ $(od -An -tx1 -j18 -N2 "$file" | tr -d ' \n') == "$machine" ]] || { echo "error: $program is not for $arch" >&2; exit 1; }
  done
  cp LICENSE THIRD_PARTY_NOTICES.md "$root/"
  sed -e "s|__VERSION__|$version|g" -e "s|__ARCH__|$arch|g" packaging/linux/README.txt > "$root/README.txt"
  if grep -qE '__(VERSION|ARCH)__' "$root/README.txt"; then
    echo "error: README.txt still has an unexpanded placeholder" >&2
    exit 1
  fi
  cp packaging/linux/planck.desktop "$root/share/applications/planck.desktop"
  cp packaging/linux/60-planck-uinput.rules "$root/share/planck/60-planck-uinput.rules"
  cp packaging/linux/planck-host.service "$root/share/systemd/user/planck-host.service"
  cp scripts/install-go-linux.sh "$root/install.sh"
  chmod 0755 "$root/bin/planck-client" "$root/bin/planck-host" "$root/install.sh"
  for png in assets/png/linux-hicolor/planck-*.png; do
    size=${png##*-}
    size=${size%.png}
    mkdir -p "$root/share/icons/hicolor/${size}x${size}/apps"
    cp "$png" "$root/share/icons/hicolor/${size}x${size}/apps/planck.png"
  done
  COPYFILE_DISABLE=1 tar "${tar_flags[@]}" -C "$stage" -czf "$work/$name.tar.gz" "$name"
  (cd "$work" && sha256 "$name.tar.gz" > "$name.tar.gz.sha256")
  mv "$work/$name.tar.gz" "$work/$name.tar.gz.sha256" "$dist/"
  /bin/ls -lh "$dist/$name.tar.gz"
done
