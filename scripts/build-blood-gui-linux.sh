#!/usr/bin/env bash
# Copyright 2026 Planck contributors. Licensed under the Apache License, Version 2.0.
# Use the locked Blood 0.0.22 UI as a local workspace member for its Linux
# system dependencies. Leave the verified package store and source tree intact.
#
# scripts/bundle-blood-linux.sh also sets, for a release build:
#   PLANCK_HOST_OUT   build planck_host from the same copy, to this path
#   PLANCK_STAMP      stamp the copy with "<commit> <build date>"
set -euo pipefail
cd "$(dirname "$0")/.."
export BLOOD_CC="$PWD/scripts/blood-ui-linux-cc.sh"
export WGPU_PREFIX=${WGPU_PREFIX:-"$HOME/.local/share/toolbox/planck/wgpu-native-29.0.1.1"}
out=${1:-"$PWD/planck-gui"}
out=$(realpath -m -- "$out")
blood pkg fetch
scratch=${BLOOD_GUI_SCRATCH:-"$HOME/dev/agentic-scratchpads/planck/$(git branch --show-current)"}
mkdir -p "$scratch"
stage=$(mktemp -d "$scratch/gui.XXXXXXXX")
trap 'rm -rf -- "$stage"' EXIT
cp -R blood assets workspace.blood "$stage/"
# shellcheck disable=SC2086
[[ -z "${PLANCK_STAMP:-}" ]] || scripts/stamp-blood-version.sh "$stage" $PLANCK_STAMP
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
# Apply Planck's input and window lifetime fixes in this copy only.
chmod u+w pkg/ui/linux/{x11_linux.c,wayland_linux.c,shell_linux.h,shell_linux.c,ui_linux.h,wgpu_linux.c}
patch --batch --fuzz=0 -p0 < "$OLDPWD/scripts/blood-ui-linux-input.patch"
# Build the pointer protocol bindings into the same staged shell as the window.
chmod u+w pkg/ui/linux pkg/ui/linux/protocols_linux.c
cp blood/cmd/planck_gui/{fullscreen_linux,pacing_linux,video_linux,pointer_linux,buttons_linux,window_keys,syskeys,syskeys_linux,cursor_linux,cursor_wayland,drop_linux,drop_x11,drop_wayland,hotkeys_linux,hotkey_portal_linux}.h pkg/ui/linux/
cp blood/pkg/decode_vaapi/wayland_window.h pkg/ui/linux/
for proto in relative-pointer pointer-constraints keyboard-shortcuts-inhibit; do
    xml="$(pkg-config --variable=pkgdatadir wayland-protocols)/unstable/$proto/$proto-unstable-v1.xml"
    wayland-scanner client-header "$xml" "pkg/ui/linux/$proto.h"
    wayland-scanner private-code "$xml" "pkg/ui/linux/$proto.c"
    printf '\n#undef WL_PRIVATE\n#include "%s.c"\n' "$proto" >> pkg/ui/linux/protocols_linux.c
done
sed -i '/^#include "x11_linux.c"/i#include "fullscreen_linux.h"\n#include "hotkeys_linux.h"\n#include "pacing_linux.h"\n#include "pointer_linux.h"\n#include "syskeys_linux.h"\n#include "video_linux.h"' pkg/ui/linux/shell_linux.c
sed -i '/^        uint8_t type = ev->response_type/i\        if ((ev->response_type \& 0x7Fu) == XCB_GE_GENERIC) planck_x11_motion(s, ev);' pkg/ui/linux/x11_linux.c
# One of our windows can ask Wayland to raise the other.
cp blood/cmd/planck_gui/window_linux.h pkg/ui/linux/
xml="$(pkg-config --variable=pkgdatadir wayland-protocols)/staging/xdg-activation/xdg-activation-v1.xml"
wayland-scanner client-header "$xml" pkg/ui/linux/xdg-activation.h
wayland-scanner private-code "$xml" pkg/ui/linux/xdg-activation.c
printf '\n#undef WL_PRIVATE\n#include "xdg-activation.c"\n' >> pkg/ui/linux/protocols_linux.c
sed -i '/^#include "x11_linux.c"/a#include "window_linux.h"' pkg/ui/linux/shell_linux.c
if [[ "${1:-}" == --test-?* && "$1" != --test-all ]]; then
    # Exercise the staged toolkit callbacks. Never connect to the desktop.
    unset DISPLAY WAYLAND_DISPLAY WAYLAND_SOCKET DBUS_SESSION_BUS_ADDRESS
    name=${1#--test-}
    wayland-scanner server-header "$xml" pkg/ui/linux/xdg-activation-server.h
    # shellcheck disable=SC2046
    clang -std=c23 -Wall -Wextra -Wshadow -Werror -O1 -ffunction-sections -fdata-sections \
        -I pkg/ui/linux -include "$OLDPWD/scripts/blood-ui-linux-libs.h" $(pkg-config --cflags dbus-1) \
        -D_POSIX_C_SOURCE=200809L "blood/tests/${name}_linux_test.c" blood/cmd/planck_gui/hotkey_portal_linux.c \
        pkg/ui/linux/protocols_linux.c \
        -Wl,--gc-sections -lxcb -lxcb-randr -lxcb-xinput -lxcb-render -lxcb-xtest -lxkbcommon \
        -lwayland-client -lwayland-server -lwayland-cursor -ldbus-1 -lm -o "$name-test"
    export XAUTHORITY="$stage/test.auth"
    touch "$XAUTHORITY"
    cookie=$(mcookie)
    xauth add :0 . "$cookie"
    coproc Xvfb -extension GLX -displayfd 1 -screen 0 640x480x24 -nolisten tcp -auth "$XAUTHORITY"
    xvfb=$COPROC_PID
    bus=
    trap 'kill $bus "$xvfb" 2>/dev/null || true; wait "$xvfb" || true; rm -rf -- "$stage"' EXIT
    read -r display <&"${COPROC[0]}"
    xauth add ":$display" . "$cookie"
    if [[ "$name" == hotkeys ]]; then
        # A bus of its own that starts no services, so no real desktop portal can answer.
        cat > bus.conf <<BUS
<busconfig><type>session</type><listen>unix:path=$stage/bus</listen><policy context="default">
<allow send_destination="*" eavesdrop="true"/><allow eavesdrop="true"/><allow own="*"/></policy></busconfig>
BUS
        bus=$(dbus-daemon --config-file=bus.conf --fork --print-pid=1)
        export DBUS_SESSION_BUS_ADDRESS="unix:path=$stage/bus"
    fi
    PLANCK_TEST_XVFB=":$display" "./$name-test"
    exit 0
fi
sed -i 's|"blood/cmd/\*"|"blood/cmd/*", "pkg/**"|' workspace.blood
ui_manifests=(blood/{cmd/planck_gui,pkg/ui_app,pkg/mobile_ui}/package.blood)
if [[ -f blood/cmd/planck_ios/package.blood ]]; then
    ui_manifests+=(blood/cmd/planck_ios/package.blood)
fi
sed -i 's/name: "ui", source: .Blood, allow_ffi: true, allow_callbacks: \["blood_ui_live_relayout_cb"\]/name: "ui", allow_ffi: true/; s/name: "ui.tokens", source: .Blood/name: "ui.tokens"/' "${ui_manifests[@]}"
if [[ "${1:-}" == --test || "${1:-}" == --test-all ]]; then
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
    if [[ "$1" == --test-all ]]; then
        # The compiler follows callers into the UI even for non-UI packages.
        # Run the entire suite in this workspace with its shared Go fixtures.
        (cd "$OLDPWD" && cp -R --parents cmd/planck-{host,client}/rsrc_windows_amd64.syso \
            pkg/{decode/vt,player,pyrowave/ref,wire}/testdata pkg/pyrowave/shaders/msl/decode.metal "$stage/")
        # These cases expect an AMD render node first, with VA-API encode,
        # decode and DMA-BUF export. Keep the fixtures in every run.
        hardware=()
        if [[ ${PLANCK_LIVE_RADEON_TEST:-0} != 1 ]]; then
            echo "Live Radeon and VA-API tests require PLANCK_LIVE_RADEON_TEST=1" >&2
            hardware=(--skip-tag live-radeon)
            if ! compgen -G '/dev/dri/renderD*' >/dev/null && [[ -z ${VK_DRIVER_FILES:-${VK_ICD_FILENAMES:-}} ]]; then
                echo "Window tests need a render node or a Vulkan driver set in VK_DRIVER_FILES" >&2
                hardware+=(--skip-tag live-vulkan)
            fi
        fi
        blood test --release "${hardware[@]}" blood/pkg/* blood/cmd/*
    else
        blood test --release blood/pkg/session blood/cmd/planck_gui blood/pkg/ui_app blood/pkg/power
    fi
else
    # The release dependency store excludes the upstream test runner.
    sed -i '/test_deps: .*"verify"/d' pkg/ui/package.blood
    blood build --release blood/cmd/planck_gui -o "$out"
    [[ -z "${PLANCK_HOST_OUT:-}" ]] || blood build --release blood/cmd/planck_host -o "$PLANCK_HOST_OUT"
fi
