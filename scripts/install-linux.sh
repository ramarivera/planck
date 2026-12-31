#!/usr/bin/env bash
# The normal checkout install uses Blood. Go archives carry install-go-linux.sh.
set -euo pipefail
unset CDPATH

self=$(readlink -f -- "$0" 2>/dev/null || printf '%s\n' "$0")
dir=$(cd -- "$(dirname -- "$self")" && pwd -P)
if [[ -f "$dir/install-blood-linux.sh" && ! "$self" -ef "$dir/install-blood-linux.sh" ]]; then
  if [[ -x "$dir/install-blood-linux.sh" ]]; then
    exec "$dir/install-blood-linux.sh" "$@"
  fi
  exec bash "$dir/install-blood-linux.sh" "$@"
fi

if [[ -f "$dir/bin/planck-client" && -f "$dir/bin/planck-host" && -f "$dir/install.sh" &&
      -s "$dir/licenses/Blood.txt" && ! "$self" -ef "$dir/install.sh" ]]; then
  if [[ -x "$dir/install.sh" ]]; then
    exec "$dir/install.sh" "$@"
  fi
  exec bash "$dir/install.sh" "$@"
fi

echo "error: install-blood-linux.sh not found next to $self" >&2
exit 1
