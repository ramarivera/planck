#!/usr/bin/env bash
# The normal checkout install uses Blood. Go archives carry install-go-linux.sh.
set -euo pipefail
exec "$(dirname "$0")/install-blood-linux.sh" "$@"
