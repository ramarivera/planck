#!/usr/bin/env bash
# Build the macOS release files of the Blood port in dist/blood/:
# planck-<version>-macos-<arch>.dmg and its .sha256.
#
#   scripts/release-blood-macos.sh [--arch arm64|amd64] [--prebuilt-app PATH]
#                                  [--skip-sign] [--skip-notarize]
#
# The options, signing (PLANCK_SIGN_IDENTITY, PLANCK_SIGN_KEYCHAIN),
# notarization and the disk image are those of scripts/release-macos.sh, which
# does the work with the app that scripts/bundle-blood-macos.sh builds (or with
# --prebuilt-app PATH when packaging an existing bundle).
set -euo pipefail
unset CDPATH
script=$0
if [[ -L "$script" ]]; then
  script=$(perl -MCwd=abs_path -e 'print abs_path(shift) // die "cannot resolve script"' -- "$script")
fi
export PLANCK_BUNDLE_SCRIPT=scripts/bundle-blood-macos.sh
export PLANCK_RELEASE_DIR=${PLANCK_RELEASE_DIR:-dist/blood}
exec "$(dirname "$script")/release-macos.sh" "$@"
