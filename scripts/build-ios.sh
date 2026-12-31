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
export PLANCK_DEPS="$deps" BLOOD_CC="$PWD/scripts/blood-macos-cc.sh"
export BLOOD_IOS_SDK="$(xcrun --sdk iphoneos --show-sdk-path)"
export BLOOD_IOS_SIMULATOR_SDK="$(xcrun --sdk iphonesimulator --show-sdk-path)"
export PATH="$HOME/.blood/bin:$PATH"
export BLOOD_JOBS=4
blood pkg fetch
blood build planck.ios --target "$target" --emit staticlib --emit-header "$out/core/PlanckCore.h" -o "$out/core/libPlanckCore.a"
xcodegen generate --spec ios/project.yml
xcodebuild -project ios/Planck.xcodeproj -scheme Planck -configuration Release -sdk "$sdk" \
  -destination "$destination" -derivedDataPath "$out" -jobs 4 ARCHS=arm64 \
  PLANCK_CORE="$out/core" PLANCK_DEPS="$deps" CODE_SIGNING_ALLOWED=NO build
app="$out/Build/Products/Release-$sdk/Planck.app"
licenses="$app/Licenses"
mkdir -p "$licenses"
cp LICENSE THIRD_PARTY_NOTICES.md "$deps"/licenses/*.txt "$licenses/"
cp "$HOME/.blood/default/LICENSE" "$licenses/Blood.txt"
cp "$HOME/.blood/default/THIRD-PARTY-NOTICES.md" "$licenses/Blood-third-party-notices.md"
cp "$HOME/.blood/default/UNICODE-LICENSE.txt" "$licenses/Blood-Unicode.txt"
echo "$app"
