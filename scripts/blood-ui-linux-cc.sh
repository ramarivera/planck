#!/usr/bin/env bash
# Copyright 2026 Planck contributors. Licensed under the Apache License, Version 2.0.
# BLOOD_CC for the pinned Linux desktop toolkit. Pass the original compiler
# options through, including the external package's inline assembly restriction.
#
# With PLANCK_DEPS (a scripts/build-blood-deps.sh folder) the headers and the
# static libraries come from there, and no other folder is searched at run time.
set -eu
if [[ -n "${PLANCK_DEPS:-}" ]]; then
    WGPU_PREFIX=$PLANCK_DEPS
    args=("-I$PLANCK_DEPS/include" "-I$PLANCK_DEPS/include/opus")
    for arg in "$@"; do
        [[ "$arg" == -Wl,-rpath,* ]] || args+=("$arg")
    done
    set -- "${args[@]}"
fi
prefix=${WGPU_PREFIX:-"$HOME/.local/share/toolbox/planck/wgpu-native-29.0.1.1"}
for arg in "$@"; do
    case "$arg" in
        */pkg/ui/linux/*.c|pkg/ui/linux/*.c)
            if [[ -f "${arg%/*}/ui_linux.h" ]]; then
                exec /usr/bin/clang -D_POSIX_C_SOURCE=200809L -DUI_LINUX_HAS_WGPU=1 \
                    -I"$prefix/include" -I"${arg%/*}" \
                    -include "$(dirname "$0")/blood-ui-linux-libs.h" "$@"
            fi
            ;;
    esac
done
if [[ -n "${PLANCK_DEPS:-}" ]]; then
    # GNU ld reads a static library once, where it is named. Blood names each only
    # where the first package asks for it, which can be before ngtcp2's OpenSSL part.
    openssl=(-lssl -lcrypto)
    for arg in "$@"; do
        case "$arg" in -c|-E|-S|-r|-shared|-fsyntax-only|--version|-v|-dump*|-print*) openssl=() ;; esac
    done
    exec /usr/bin/clang -L"$prefix/lib" -Wl,--exclude-libs,ALL "$@" "${openssl[@]}"
fi
exec /usr/bin/clang -L"$prefix/lib" -Wl,-rpath,"$prefix/lib" "$@"
