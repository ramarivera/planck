#!/usr/bin/env bash
# Copyright 2026 Planck contributors. Licensed under the Apache License, Version 2.0.
set -euo pipefail
cd "$(dirname "$0")/.."
sdk=${PLANCK_IOS_SDK:-iphonesimulator}
case "$sdk" in
  iphonesimulator) target=ios-sim-arm64; destination='generic/platform=iOS Simulator' ;;
  iphoneos) target=ios-arm64; destination='generic/platform=iOS' ;;
  *) echo "Use iphoneos or iphonesimulator" >&2; exit 2 ;;
esac
deps="${PLANCK_IOS_DEPS_ROOT:-$HOME/.local/share/toolbox/planck/ios/deps}/$sdk"
for lib in ngtcp2_crypto_ossl ngtcp2 ssl crypto opus; do
  [[ -f "$deps/lib/lib$lib.a" ]] || { echo "Missing lib$lib.a. Run mise run ios:deps first." >&2; exit 1; }
done
out="${PLANCK_IOS_BUILD_ROOT:-$HOME/Library/Developer/Xcode/DerivedData/PlanckViewer}/$sdk"
mkdir -p "$out/core"
licenses_stage="$out/licenses"
rm -rf "$licenses_stage"
mkdir -p "$licenses_stage"
cp LICENSE THIRD_PARTY_NOTICES.md "$deps"/licenses/*.txt "$licenses_stage/"
cp "$HOME/.blood/default/LICENSE" "$licenses_stage/Blood.txt"
cp "$HOME/.blood/default/THIRD-PARTY-NOTICES.md" "$licenses_stage/Blood-third-party-notices.md"
cp "$HOME/.blood/default/UNICODE-LICENSE.txt" "$licenses_stage/Blood-Unicode.txt"

team="${PLANCK_IOS_TEAM:-}"
sign="${PLANCK_IOS_SIGN:-auto}"
if [[ "$sdk" != iphoneos ]]; then
  sign=0
elif [[ "$sign" == auto ]]; then
  if [[ -n "$team" ]]; then sign=1; else sign=0; fi
fi
if [[ "$sign" == 1 && -z "$team" ]]; then
  echo "Signed iphoneos builds require PLANCK_IOS_TEAM (for example TRGDCMBX3J)." >&2
  exit 1
fi

export PLANCK_DEPS="$deps" BLOOD_CC="$PWD/scripts/blood-macos-cc.sh"
export BLOOD_IOS_SDK="$(xcrun --sdk iphoneos --show-sdk-path)"
export BLOOD_IOS_SIMULATOR_SDK="$(xcrun --sdk iphonesimulator --show-sdk-path)"
export PATH="$HOME/.blood/bin:$PATH"
export BLOOD_JOBS=4
blood pkg fetch
blood build planck.ios --target "$target" --emit staticlib --emit-header "$out/core/PlanckCore.h" -o "$out/core/libPlanckCore.a"
xcodegen generate --spec ios/project.yml

sign_args=()
if [[ "$sign" == 1 ]]; then
  sign_args+=(CODE_SIGNING_ALLOWED=YES "DEVELOPMENT_TEAM=$team")
  if [[ -n "${PLANCK_IOS_PROFILE:-}" ]]; then
    sign_args+=(CODE_SIGN_STYLE=Manual "PROVISIONING_PROFILE_SPECIFIER=$PLANCK_IOS_PROFILE")
  else
    sign_args+=(CODE_SIGN_STYLE=Automatic)
  fi
  if [[ -n "${PLANCK_IOS_SIGN_IDENTITY:-}" ]]; then
    sign_args+=("CODE_SIGN_IDENTITY=$PLANCK_IOS_SIGN_IDENTITY")
  fi
  if [[ -n "${PLANCK_SIGN_KEYCHAIN:-}" ]]; then
    keychain_escaped="${PLANCK_SIGN_KEYCHAIN//\\/\\\\}"
    keychain_escaped="${keychain_escaped//\"/\\\"}"
    sign_args+=("OTHER_CODE_SIGN_FLAGS=--keychain \"$keychain_escaped\"")
  fi
else
  sign_args+=(CODE_SIGNING_ALLOWED=NO)
fi

xcodebuild -project ios/Planck.xcodeproj -scheme Planck -configuration Release -sdk "$sdk" \
  -destination "$destination" -derivedDataPath "$out" -jobs 4 ARCHS=arm64 \
  PLANCK_CORE="$out/core" PLANCK_DEPS="$deps" PLANCK_LICENSES="$licenses_stage" \
  "${sign_args[@]}" build
app="$out/Build/Products/Release-$sdk/Planck.app"
test -f "$app/Assets.car"
test -f "$app/Licenses/Blood.txt"
if [[ "$sign" == 1 ]]; then
  test -f "$app/embedded.mobileprovision"
  codesign --verify --deep --strict "$app"
  signed_team="$(codesign -dvv "$app" 2>&1 | sed -n 's/^TeamIdentifier=//p' | head -n 1)"
  if [[ "$signed_team" != "$team" ]]; then
    echo "Expected TeamIdentifier=$team, got '${signed_team:-none}'" >&2
    exit 1
  fi
fi
echo "$app"
