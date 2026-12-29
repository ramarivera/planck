#!/usr/bin/env bash
# Copyright 2026 Planck contributors. Licensed under the Apache License, Version 2.0.
# Use the locked Blood 0.0.22 UI as a local workspace member for its Linux
# system dependencies. Leave the verified package store and source tree intact.
set -euo pipefail
cd "$(dirname "$0")/.."
export BLOOD_CC="$PWD/scripts/blood-ui-linux-cc.sh"
export WGPU_PREFIX=${WGPU_PREFIX:-"$HOME/.local/share/toolbox/planck/wgpu-native-29.0.1.1"}
out=${1:-"$PWD/planck-gui"}
out=$(realpath -m -- "$out")
blood pkg fetch
scratch="$HOME/dev/agentic-scratchpads/planck/$(git branch --show-current)"
mkdir -p "$scratch"
stage=$(mktemp -d "$scratch/gui.XXXXXXXX")
trap 'rm -rf -- "$stage"' EXIT
cp -R blood assets workspace.blood "$stage/"
# Recreate Blood's upstream directory layout for its relative batch paths.
while read -r hash path; do
    [[ "$hash" =~ ^[0-9a-f]{64}$ ]] || { echo "Invalid dependency hash" >&2; exit 1; }
    case "$path" in
        pkg/abi|pkg/ui|pkg/ui/authority|pkg/ui/doc|pkg/ui/handoff|pkg/ui/render_plan|pkg/ui/tokens) ;;
        *) echo "Unexpected dependency $path" >&2; exit 1 ;;
    esac
    mkdir -p "$stage/$path"
    cp -R ".blood/pkgs/$hash/." "$stage/$path/"
done < <(awk -F'"' '/hash: "blake3:/ { hash=substr($2,8) } /path: "pkg\// { print hash, $2 }' package.lock)
cd "$stage"
# The pinned UI discards key releases, secondary clicks and horizontal scroll.
# Add physical transitions alongside normal text input in this copy only.
chmod u+w pkg/ui/linux/{x11,wayland}_linux.c
patch --batch --fuzz=0 -p0 < "$OLDPWD/scripts/blood-ui-linux-input.patch"
sed -i 's|"blood/cmd/\*"|"blood/cmd/*", "pkg/**"|' workspace.blood
sed -i 's/name: "ui", source: .Blood, allow_ffi: true, allow_callbacks: \["blood_ui_live_relayout_cb"\]/name: "ui", allow_ffi: true/; s/name: "ui.tokens", source: .Blood/name: "ui.tokens"/' blood/{cmd/planck_gui,pkg/ui_app}/package.blood
if [[ "${1:-}" == --test ]]; then
    # Native workspace tests type-check the toolkit's own tests too. Fetch
    # only their missing test dependency from the same upstream revision.
    rev=$(awk -F'"' '/commit: "/ { print $2; exit }' "$OLDPWD/package.lock")
    [[ "$rev" =~ ^[0-9a-f]{40}$ ]]
    if [[ -z "${BLOOD_SOURCE:-}" ]]; then
        BLOOD_SOURCE="$stage/upstream"
        git init -q "$BLOOD_SOURCE"
        git -C "$BLOOD_SOURCE" fetch --quiet --depth=1 https://github.com/anomalyco/blood.git "$rev"
    fi
    git -C "$BLOOD_SOURCE" archive "$rev" pkg/verify | tar -xf -
    blood test --release blood/pkg/session blood/cmd/planck_gui blood/pkg/ui_app blood/pkg/power
else
    # The release dependency store excludes the upstream test runner.
    sed -i '/test_deps: .*"verify"/d' pkg/ui/package.blood
    blood build --release blood/cmd/planck_gui -o "$out"
fi
