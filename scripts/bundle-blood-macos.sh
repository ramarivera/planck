#!/usr/bin/env bash
# Build and assemble Planck.app from the Blood port. The app has the layout,
# names, Info.plist, entitlements and signing of scripts/bundle-macos.sh:
# planck-client (the app and the command line) and planck-host in
# Contents/MacOS, plus the licences of the libraries inside them in
# Contents/Resources/licenses.
#
#   scripts/bundle-blood-macos.sh [--arch arm64|amd64]
#
# The default arch is this Mac's. The bundle goes to
# ${PLANCK_DIST_DIR:-dist/blood}/macos-<arch>/Planck.app.
#
# Signing: PLANCK_SIGN_IDENTITY names a codesigning identity, such as
# "Developer ID Application: Name (TEAMID)". Unset or "-", the bundle is
# signed ad hoc: it runs on this Mac but Gatekeeper refuses it elsewhere.
#
# BLOOD_JOBS sets the number of compile jobs.
set -euo pipefail
cd "$(dirname "$0")/.."

arch=$(uname -m)
[[ "$arch" == x86_64 ]] && arch=amd64
while [[ $# -gt 0 ]]; do
  case "$1" in
    --arch) arch=${2:?--arch needs arm64 or amd64}; shift 2 ;;
    *) echo "usage: $0 [--arch arm64|amd64]" >&2; exit 2 ;;
  esac
done
case "$arch" in
  arm64) machine=arm64 target=macos-arm64 ;;
  amd64) machine=x86_64 target=macos-x64 ;;
  *) echo "error: --arch must be arm64 or amd64, not $arch" >&2; exit 2 ;;
esac
die() { echo "error: $*" >&2; exit 1; }
command -v blood >/dev/null || die "blood is not installed; workspace.blood names the version"
[[ -z "${PLANCK_TELEMETRY_APP_ID:-}${PLANCK_OFFICIAL_BUILD:-}" ]] ||
  echo "warning: the Blood programs have no telemetry sender yet, so PLANCK_TELEMETRY_APP_ID and PLANCK_OFFICIAL_BUILD do nothing" >&2

version=$(scripts/version.sh)
commit=$(git rev-parse --short=12 HEAD 2>/dev/null || echo unknown)
build_date=$(date -u +%Y-%m-%dT%H:%M:%SZ)
build=$(date -u +%Y%m%d%H%M)
identity="${PLANCK_SIGN_IDENTITY:--}"
out="${PLANCK_DIST_DIR:-dist/blood}/macos-$arch"
mkdir -p "$out"
out=$(cd "$out" && pwd -P)
app="$out/Planck.app"
ent=packaging/macos/Planck.entitlements
toolchain=$(dirname "$(perl -MCwd=realpath -e 'print realpath(shift)' "$(command -v blood)")")
MACOSX_DEPLOYMENT_TARGET=$(plutil -extract LSMinimumSystemVersion raw -o - packaging/macos/Info.plist)
export MACOSX_DEPLOYMENT_TARGET

echo "==> planck-client, planck-host ($version, darwin/$arch)"
deps=$(scripts/build-blood-deps.sh "$machine")
work=$(mktemp -d "$out/.build.XXXXXX")
trap 'rm -rf -- "$work"' EXIT
mkdir "$work/src" "$work/bin"
# The locale tables and Metal shaders are read from these folders.
mkdir -p "$work/src/pkg/decode/vt" "$work/src/pkg/pyrowave/shaders"
cp -R blood assets workspace.blood package.lock "$work/src/"
cp -R pkg/decode/vt/testdata "$work/src/pkg/decode/vt/"
cp -R pkg/pyrowave/shaders/msl "$work/src/pkg/pyrowave/shaders/"
scripts/stamp-blood-version.sh "$work/src" "$commit" "$build_date"
# Link the pinned static libraries instead of Homebrew's shared ones.
for package in audio quic_mtls; do
  file="$work/src/blood/pkg/$package/package.blood"
  sed -e 's|, "-Wl,-rpath,/opt/homebrew/lib"||' \
      -e "s|/opt/homebrew/include/planck-openssl|$deps/include|g" -e "s|/opt/homebrew/lib/planck-openssl|$deps/lib|g" \
      -e "s|/opt/homebrew|$deps|g" -e 's|, "-[IL]/usr/local[^"]*"||g' "$file" > "$file.new"
  mv "$file.new" "$file"
  if grep -n 'macos: Link' -A 5 "$file" | grep -E '/opt/homebrew|/usr/local'; then die "$file still names Homebrew's folders"; fi
done
(cd "$work/src"
  blood pkg fetch
  blood build --release --target "$target" blood/cmd/planck_gui -o "$work/bin/planck-client"
  blood build --release --target "$target" blood/cmd/planck_host -o "$work/bin/planck-host")

echo "==> check what the programs load"
for program in planck-client planck-host; do
  file="$work/bin/$program"
  [[ "$(lipo -archs "$file")" == "$machine" ]] || die "$program is not $machine"
  if otool -L "$file" | tail -n +2 | grep -vE '^[[:space:]]+(/System/Library/|/usr/lib/)'; then
    die "$program loads libraries that are not part of macOS"
  fi
  if otool -l "$file" | grep -A 2 LC_RPATH; then die "$program looks for libraries in a private folder"; fi
  minos=$(otool -l "$file" | awk '$1 == "minos" { print $2; exit }')
  [[ "$minos" == "$MACOSX_DEPLOYMENT_TARGET" ]] || die "$program needs macOS $minos, not $MACOSX_DEPLOYMENT_TARGET"
done

echo "==> $app"
rm -rf "$app"
mkdir -p "$app/Contents/MacOS" "$app/Contents/Resources/licenses"
cp "$work/bin/planck-client" "$work/bin/planck-host" "$app/Contents/MacOS/"
cp assets/AppIcon.icns "$app/Contents/Resources/AppIcon.icns"
cp LICENSE THIRD_PARTY_NOTICES.md "$app/Contents/Resources/"
cp "$deps"/licenses/* "$app/Contents/Resources/licenses/"
scripts/blood-licenses.sh "$toolchain" "$app/Contents/Resources/licenses"
sed -e "s/__VERSION__/$version/" -e "s/__BUILD__/$build/" packaging/macos/Info.plist > "$app/Contents/Info.plist"
plutil -lint "$app/Contents/Info.plist" >/dev/null
printf 'APPL????' > "$app/Contents/PkgInfo"

sign=(codesign --force --options runtime -s "$identity")
if [[ "$identity" == "-" ]]; then
  echo "warning: signing ad hoc. Set PLANCK_SIGN_IDENTITY to a Developer ID Application identity for a build other Macs accept." >&2
else
  sign+=(--timestamp)
fi
echo "==> sign ($identity)"
"${sign[@]}" --identifier gg.planck.app.host "$app/Contents/MacOS/planck-host"
"${sign[@]}" --entitlements "$ent" --identifier gg.planck.app "$app"
codesign --verify --deep --strict "$app"
echo "==> signature ok: $app"
