#!/usr/bin/env bash
# Run Planck's native tests with the same static libraries as the app.
set -euo pipefail
cd "$(dirname "$0")/.."
PLANCK_DEPS=$(scripts/build-blood-deps.sh)
export PLANCK_DEPS
case $(uname -s) in
  Darwin)
    export BLOOD_CC="$PWD/scripts/blood-macos-cc.sh" BLOOD_DIRECT_LD=0
    blood pkg fetch
    blood test --release blood/pkg/* blood/cmd/*
    ;;
  Linux) scripts/build-blood-gui-linux.sh --test-all ;;
  *) echo "Planck needs Linux or macOS here" >&2; exit 1 ;;
esac
