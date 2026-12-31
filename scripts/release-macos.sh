#!/usr/bin/env bash
# Build the macOS release files in dist/: planck-<version>-macos-<arch>.dmg
# and its .sha256.
#
#   scripts/release-macos.sh [--arch arm64|amd64] [--prebuilt-app PATH]
#                            [--skip-sign] [--skip-notarize]
#
# --prebuilt-app PATH  package an already-built Planck.app instead of building
#                      from source. Verifies both binaries match --arch,
#                      re-signs when PLANCK_SIGN_IDENTITY is set and not "-",
#                      verifies signatures, and builds the DMG + .sha256.
# --skip-sign          sign ad hoc (or keep the prebuilt app's existing
#                      signature), even when PLANCK_SIGN_IDENTITY is set. The
#                      DMG is not signed and nothing goes to Apple.
# --skip-notarize      sign, but send nothing to Apple.
#
# Signing: PLANCK_SIGN_IDENTITY names a codesigning identity, such as
# "Developer ID Application: Name (TEAMID)". PLANCK_SIGN_KEYCHAIN optionally
# points to a keychain file (passed to `codesign --keychain`) so noninteractive
# SSH/CI builds can sign without modifying the user keychain search list.
#
# With a Developer ID identity (PLANCK_SIGN_IDENTITY) the app and the DMG
# are notarized and stapled unless --skip-notarize is given; the
# credentials must then be set, from one of:
#   APPLE_API_KEY_PATH, APPLE_API_KEY_ID, APPLE_API_ISSUER_ID
#       an App Store Connect API key (the release workflow uses this)
#   PLANCK_NOTARY_PROFILE
#       a keychain profile from `xcrun notarytool store-credentials`
set -euo pipefail
unset CDPATH
script=$0
[[ "$script" == /* ]] || script=$PWD/$script
if [[ -L "$script" ]]; then
  script=$(perl -MCwd=abs_path -e 'print abs_path(shift) // die "cannot resolve script"' -- "$script")
fi
caller_pwd=$PWD
cd "$(dirname "$script")/.."
# scripts/release-blood-macos.sh points these at the Blood build.
bundle=${PLANCK_BUNDLE_SCRIPT:-scripts/bundle-macos.sh}
dist=${PLANCK_RELEASE_DIR:-dist}

usage() { sed -n '2,/^set -euo/p' "$script" | sed '$d' | sed 's/^# \{0,1\}//'; }
die() { echo "error: $*" >&2; exit 1; }
resolve_input_path() {
  local p=$1
  case "$p" in
    /*) printf '%s' "$p" ;;
    *)
      if [[ -e "$caller_pwd/$p" ]]; then
        printf '%s' "$caller_pwd/$p"
      else
        printf '%s' "$p"
      fi
      ;;
  esac
}

arch=$(uname -m)
[[ "$arch" == x86_64 ]] && arch=amd64
prebuilt_app=""
sign=1
notarize=1
while [[ $# -gt 0 ]]; do
  case "$1" in
    --arch)
      [[ $# -ge 2 && -n "$2" ]] || { echo "error: --arch needs arm64 or amd64" >&2; exit 2; }
      arch=$2; shift 2 ;;
    --prebuilt-app)
      [[ $# -ge 2 && -n "$2" ]] || { echo "error: --prebuilt-app needs a Planck.app path" >&2; exit 2; }
      [[ -z "$prebuilt_app" ]] || { echo "error: --prebuilt-app specified more than once" >&2; exit 2; }
      prebuilt_app=$2; shift 2 ;;
    --skip-sign) sign=0; shift ;;
    --skip-notarize) notarize=0; shift ;;
    -h|--help) usage; exit 0 ;;
    *) echo "usage: $0 [--arch arm64|amd64] [--prebuilt-app PATH] [--skip-sign] [--skip-notarize]" >&2; exit 2 ;;
  esac
done
[[ "$arch" == arm64 || "$arch" == amd64 ]] || { echo "error: --arch must be arm64 or amd64, not $arch" >&2; exit 2; }

sign_keychain=""
if [[ $sign -eq 1 && -n "${PLANCK_SIGN_KEYCHAIN:-}" ]]; then
  sign_keychain=$(resolve_input_path "$PLANCK_SIGN_KEYCHAIN")
  [[ -f "$sign_keychain" && -r "$sign_keychain" ]] || die "PLANCK_SIGN_KEYCHAIN is not a readable file: $PLANCK_SIGN_KEYCHAIN"
  sign_keychain="$(cd "$(dirname "$sign_keychain")" && pwd -P)/$(basename "$sign_keychain")"
fi

if [[ $sign -eq 0 ]]; then
  export PLANCK_SIGN_IDENTITY=-
  unset PLANCK_SIGN_KEYCHAIN
  sign_keychain=""
elif [[ -n "$sign_keychain" ]]; then
  export PLANCK_SIGN_KEYCHAIN="$sign_keychain"
fi
identity="${PLANCK_SIGN_IDENTITY:--}"
if [[ -n "$sign_keychain" && "$identity" == "-" ]]; then
  die "PLANCK_SIGN_KEYCHAIN requires a non-ad-hoc PLANCK_SIGN_IDENTITY"
fi
if [[ "$identity" == "-" ]]; then
  [[ $notarize -eq 1 ]] && echo "warning: no Developer ID identity, so nothing is notarized. Gatekeeper will refuse this DMG on other Macs." >&2
  notarize=0
elif [[ $notarize -eq 1 && -z "${APPLE_API_KEY_PATH:-}" && -z "${PLANCK_NOTARY_PROFILE:-}" ]]; then
  echo "error: notarization needs APPLE_API_KEY_PATH, APPLE_API_KEY_ID and APPLE_API_ISSUER_ID, or PLANCK_NOTARY_PROFILE. Pass --skip-notarize to build without it." >&2
  exit 1
fi

if [[ -n "$prebuilt_app" ]]; then
  prebuilt_app=$(resolve_input_path "$prebuilt_app")
  if [[ -f "$prebuilt_app" && "$prebuilt_app" == *.dmg ]]; then
    die "--prebuilt-app expects a Planck.app bundle directory, not a disk image: $prebuilt_app"
  fi
  [[ -d "$prebuilt_app" && "$(basename "$prebuilt_app")" == *.app ]] || die "--prebuilt-app must be an existing .app bundle directory: $prebuilt_app"
  [[ -f "$prebuilt_app/Contents/Info.plist" ]] || die "$prebuilt_app is missing Contents/Info.plist"
  if [[ "$bundle" == *bundle-blood-macos.sh && ! -s "$prebuilt_app/Contents/Resources/licenses/Blood.txt" ]]; then
    die "$prebuilt_app is not a Blood bundle (missing Contents/Resources/licenses/Blood.txt)"
  fi
  lipo_arch=$arch
  [[ "$arch" == amd64 ]] && lipo_arch=x86_64
  for program in planck-client planck-host; do
    bin="$prebuilt_app/Contents/MacOS/$program"
    [[ -x "$bin" ]] || die "$prebuilt_app is missing executable Contents/MacOS/$program"
    bin_archs=$(lipo -archs "$bin") || die "could not inspect architecture of $bin"
    [[ "$bin_archs" == "$lipo_arch" ]] || die "$program in $prebuilt_app has arch '$bin_archs', want '$lipo_arch' (for --arch $arch)"
  done
fi

work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
mkdir -p "$dist"

if [[ -n "$prebuilt_app" ]]; then
  app="$work/Planck.app"
  echo "==> stage prebuilt app: $prebuilt_app"
  ditto "$prebuilt_app" "$app"
  if [[ "$identity" != "-" ]]; then
    ent=packaging/macos/Planck.entitlements
    [[ -f "$ent" ]] || die "missing entitlements file: $ent"
    app_sign=(codesign --force --options runtime --timestamp -s "$identity")
    [[ -n "$sign_keychain" ]] && app_sign+=(--keychain "$sign_keychain")
    echo "==> re-sign ($identity)"
    "${app_sign[@]}" --identifier gg.planck.app.host "$app/Contents/MacOS/planck-host"
    "${app_sign[@]}" --entitlements "$ent" --identifier gg.planck.app "$app"
  fi
  codesign --verify --deep --strict "$app"
else
  export PLANCK_DIST_DIR=$dist
  "$bundle" --arch "$arch"
  app="$dist/macos-$arch/Planck.app"
fi
version=$(/usr/libexec/PlistBuddy -c "Print :CFBundleShortVersionString" "$app/Contents/Info.plist")
[[ -n "$version" ]] || die "missing CFBundleShortVersionString in $app/Contents/Info.plist"
dmg="$work/planck-$version-macos-$arch.dmg"

notarize_file() {
  local file=$1 auth result status
  if [[ -n "${APPLE_API_KEY_PATH:-}" ]]; then
    auth=(--key "$APPLE_API_KEY_PATH" --key-id "${APPLE_API_KEY_ID:?}" --issuer "${APPLE_API_ISSUER_ID:?}")
  else
    auth=(--keychain-profile "$PLANCK_NOTARY_PROFILE")
  fi
  result="$work/notary.json"
  # notarytool can exit 0 for a rejected upload, so the status comes from the result.
  if ! xcrun notarytool submit "$file" "${auth[@]}" --wait --output-format json > "$result" ||
     ! status=$(plutil -extract status raw -o - "$result") || [[ "$status" != "Accepted" ]]; then
    echo "error: notarization status of $file is '${status:-unknown}'." >&2
    cat "$result" >&2
    exit 1
  fi
}

if [[ $notarize -eq 1 ]]; then
  echo "==> notarize the app (uploads it to Apple)"
  zip="$work/Planck.zip"
  ditto -c -k --keepParent "$app" "$zip"
  notarize_file "$zip"
  xcrun stapler staple "$app"
  xcrun stapler validate "$app"
  spctl --assess --type execute -v "$app"
fi

echo "==> $dmg"
made=0
if command -v create-dmg >/dev/null; then
  if create-dmg \
    --volname "Planck" \
    --format ULMO \
    --volicon "$app/Contents/Resources/AppIcon.icns" \
    --window-pos 200 120 \
    --window-size 600 400 \
    --background packaging/macos/background.tiff \
    --icon-size 100 \
    --icon "Planck.app" 150 190 \
    --hide-extension "Planck.app" \
    --app-drop-link 450 190 \
    --no-internet-enable \
    "$dmg" "$app" >/dev/null; then
    made=1
  else
    echo "warning: create-dmg failed; building a plain DMG with hdiutil" >&2
  fi
fi
if [[ $made -eq 0 ]]; then
  stage="$work/stage"
  mkdir "$stage"
  ditto "$app" "$stage/Planck.app"
  ln -s /Applications "$stage/Applications"
  # One step: macOS 27 fails "hdiutil convert" with "Resource temporarily unavailable".
  hdiutil create -volname Planck -srcfolder "$stage" -fs APFS -format ULMO -ov "$dmg" >/dev/null
fi
hdiutil verify -nocache "$dmg" >/dev/null

if [[ "$identity" != "-" ]]; then
  dmg_sign=(codesign --force --timestamp -s "$identity")
  [[ -n "$sign_keychain" ]] && dmg_sign+=(--keychain "$sign_keychain")
  "${dmg_sign[@]}" "$dmg"
  codesign --verify --strict "$dmg"
fi
if [[ $notarize -eq 1 ]]; then
  echo "==> notarize the DMG (uploads it to Apple)"
  notarize_file "$dmg"
  xcrun stapler staple "$dmg"
  xcrun stapler validate "$dmg"
  spctl --assess --type open --context context:primary-signature -v "$dmg"
fi

name=$(basename "$dmg")
(cd "$work" && shasum -a 256 "$name" > "$name.sha256")
mv "$dmg" "$dmg.sha256" "$dist/"
echo "==> release files:"
/bin/ls -lh "$dist/$name" "$dist/$name.sha256"
