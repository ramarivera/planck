#!/usr/bin/env bash
# Build and assemble Planck.app from the Blood port. The app has the layout,
# names, Info.plist, entitlements and signing of scripts/bundle-macos.sh:
# planck-client (the app and the command line) and planck-host in
# Contents/MacOS, plus the licences of the libraries inside them in
# Contents/Resources/licenses.
#
#   scripts/bundle-blood-macos.sh [--arch arm64|amd64]
#
# Run on an Apple silicon Mac (Blood 0.0.22 only ships a macos-arm64 compiler).
# --arch amd64 cross-compiles the Intel Mac bundle on Apple silicon using
# --target x86_64-apple-darwin --strip-blame and BLOOD_CPU=x86-64. The bundle
# goes to ${PLANCK_DIST_DIR:-dist/blood}/macos-<arch>/Planck.app.
#
# Signing: PLANCK_SIGN_IDENTITY names a codesigning identity, such as
# "Developer ID Application: Name (TEAMID)". Unset or "-", the bundle is
# signed ad hoc: it runs on this Mac but Gatekeeper refuses it elsewhere.
# PLANCK_SIGN_KEYCHAIN optionally points to a keychain file (passed to
# `codesign --keychain`) so noninteractive SSH/CI builds can sign without
# modifying the user keychain search list.
#
# BLOOD_JOBS sets the number of compile jobs. PLANCK_OFFICIAL_BUILD and
# PLANCK_TELEMETRY_APP_ID do what they do in scripts/bundle-macos.sh.
set -euo pipefail
unset CDPATH
script=$0
if [[ -L "$script" ]]; then
  script=$(perl -MCwd=abs_path -e 'print abs_path(shift) // die "cannot resolve script"' -- "$script")
fi
caller_pwd=$PWD
cd "$(dirname "$script")/.."

arch=arm64
while [[ $# -gt 0 ]]; do
  case "$1" in
    --arch) arch=${2:?--arch needs arm64 or amd64}; shift 2 ;;
    *) echo "usage: $0 [--arch arm64|amd64]" >&2; exit 2 ;;
  esac
done
die() { echo "error: $*" >&2; exit 1; }
[[ "$arch" == arm64 || "$arch" == amd64 ]] || die "--arch must be arm64 or amd64, not $arch"

identity="${PLANCK_SIGN_IDENTITY:--}"
sign_keychain=""
if [[ -n "${PLANCK_SIGN_KEYCHAIN:-}" ]]; then
  sign_keychain=$PLANCK_SIGN_KEYCHAIN
  case "$sign_keychain" in
    /*) ;;
    *)
      if [[ -e "$caller_pwd/$sign_keychain" ]]; then
        sign_keychain="$caller_pwd/$sign_keychain"
      fi
      ;;
  esac
  [[ -f "$sign_keychain" && -r "$sign_keychain" ]] || die "PLANCK_SIGN_KEYCHAIN is not a readable file: $PLANCK_SIGN_KEYCHAIN"
  sign_keychain="$(cd "$(dirname "$sign_keychain")" && pwd -P)/$(basename "$sign_keychain")"
  [[ "$identity" != "-" ]] || die "PLANCK_SIGN_KEYCHAIN requires a non-ad-hoc PLANCK_SIGN_IDENTITY"
fi

[[ "$(uname -sm)" == "Darwin arm64" ]] || die "run this on a Mac with Apple silicon (Blood 0.0.22 only ships a macos-arm64 compiler)"
command -v blood >/dev/null || die "blood is not installed; workspace.blood names the version"

version=$(scripts/version.sh)
commit=$(git rev-parse --short=12 HEAD 2>/dev/null || echo unknown)
build_date=$(date -u +%Y-%m-%dT%H:%M:%SZ)
build=$(date -u +%Y%m%d%H%M)
out="${PLANCK_DIST_DIR:-dist/blood}/macos-$arch"
mkdir -p "$out"
out=$(cd "$out" && pwd -P)
app="$out/Planck.app"
ent=packaging/macos/Planck.entitlements
toolchain=$(dirname "$(perl -MCwd=realpath -e 'print realpath(shift)' "$(command -v blood)")")
MACOSX_DEPLOYMENT_TARGET=$(plutil -extract LSMinimumSystemVersion raw -o - packaging/macos/Info.plist)
export MACOSX_DEPLOYMENT_TARGET

echo "==> planck-client, planck-host ($version, darwin/$arch)"
deps=$(scripts/build-blood-deps.sh --arch "$arch")
work=$(mktemp -d "$out/.build.XXXXXX")
trap 'rm -rf -- "$work"' EXIT
mkdir "$work/src" "$work/bin"
cp -R blood workspace.blood package.lock "$work/src/"
scripts/stamp-blood-version.sh "$work/src" "$commit" "$build_date"
# Link the pinned static libraries instead of Homebrew's shared ones. The
# compiler wrapper does that, so Blood must not call the linker itself.
export PLANCK_DEPS=$deps BLOOD_CC="$PWD/scripts/blood-macos-cc.sh" BLOOD_DIRECT_LD=0
blood_args=(--release)
lipo_arch=$arch
if [[ "$arch" == amd64 ]]; then
  # Blood 0.0.22 emits cross-shard Mach-O subtraction relocations for trap
  # blame sites that LLVM rejects on x86_64-apple-darwin (fixed upstream in
  # Blood v0.0.24). --strip-blame folds trap sites to a local symbol without
  # cross-shard relocations. BLOOD_CPU=x86-64 matches Linux/Windows so the
  # binary starts on any Intel Mac and Rosetta 2; GF(256) and OpenSSL dispatch
  # AVX2 and AES-NI at run time.
  blood_args+=(--target x86_64-apple-darwin --strip-blame)
  export BLOOD_CPU=x86-64
  lipo_arch=x86_64
fi
(cd "$work/src"
  blood pkg fetch
  blood build "${blood_args[@]}" blood/cmd/planck_gui -o "$work/bin/planck-client"
  blood build "${blood_args[@]}" blood/cmd/planck_host -o "$work/bin/planck-host")

echo "==> check what the programs load"
for program in planck-client planck-host; do
  file="$work/bin/$program"
  [[ "$(lipo -archs "$file")" == "$lipo_arch" ]] || die "$program is not $lipo_arch"
  libraries=$(otool -L "$file")
  commands=$(otool -l "$file")
  if tail -n +2 <<< "$libraries" | grep -vE '^[[:space:]]+(/System/Library/|/usr/lib/)'; then
    die "$program loads libraries that are not part of macOS"
  fi
  if grep -A 2 LC_RPATH <<< "$commands"; then die "$program looks for libraries in a private folder"; fi
  minos=$(awk '$1 == "minos" { print $2; exit }' <<< "$commands")
  [[ "$minos" == "$MACOSX_DEPLOYMENT_TARGET" ]] || die "$program needs macOS $minos, not $MACOSX_DEPLOYMENT_TARGET"
done

echo "==> $app"
rm -rf "$app"
mkdir -p "$app/Contents/MacOS" "$app/Contents/Resources/licenses" "$app/Contents/Resources/fonts"
cp "$work/bin/planck-client" "$work/bin/planck-host" "$app/Contents/MacOS/"
cp assets/AppIcon.icns "$app/Contents/Resources/AppIcon.icns"
cp assets/fonts/*.ttf assets/fonts/*.otf "$app/Contents/Resources/fonts/"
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
  [[ -n "$sign_keychain" ]] && sign+=(--keychain "$sign_keychain")
fi
echo "==> sign ($identity)"
"${sign[@]}" --identifier gg.planck.app.host "$app/Contents/MacOS/planck-host"
"${sign[@]}" --entitlements "$ent" --identifier gg.planck.app "$app"
codesign --verify --deep --strict "$app"
echo "==> signature ok: $app"
