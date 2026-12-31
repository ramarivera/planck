#!/usr/bin/env bash
# Copyright 2026 Planck contributors. Licensed under the Apache License, Version 2.0.
# BLOOD_CC for a macOS release build: take the headers and libraries that the
# Blood packages name in Homebrew's folders from PLANCK_DEPS (a
# scripts/build-blood-deps.sh folder) instead, and search no folder at run time.
set -eu
args=("-I$PLANCK_DEPS/include" "-I$PLANCK_DEPS/include/opus" "-L$PLANCK_DEPS/lib")
for arg in "$@"; do
    case "$arg" in
        -[IL]/opt/homebrew/*|-[IL]/usr/local/*|-Wl,-rpath,/opt/homebrew/*|-Wl,-rpath,/usr/local/*) ;;
        *) args+=("$arg") ;;
    esac
done
exec /usr/bin/clang -Wno-unused-command-line-argument "${args[@]}"
