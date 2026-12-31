#!/usr/bin/env bash
# Build the Blood build of Planck.app from this checkout and install it.
#
#   scripts/install-blood-macos.sh [--arch arm64|amd64] [--dest PATH] [--identity ID]
#                            [--adhoc] [--launch | --no-launch]
#                            [--bundle PATH] [--sha256 FILE|HEX]
#
# The options, the signing identity and the swap into place are those of
# scripts/install-macos.sh, which does the work with the app that
# scripts/bundle-blood-macos.sh builds.
set -euo pipefail
unset CDPATH
script=$0
if [[ -L "$script" ]]; then
  script=$(perl -MCwd=abs_path -e 'print abs_path(shift) // die "cannot resolve script"' -- "$script")
fi
export PLANCK_BUNDLE_SCRIPT=scripts/bundle-blood-macos.sh
exec "$(dirname "$script")/install-macos.sh" "$@"
