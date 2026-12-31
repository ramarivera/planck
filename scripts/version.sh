#!/usr/bin/env bash
# Print Planck's version, from Version in internal/version/version.go, and
# verify blood/pkg/version/version.blood has the same version.
#
#   scripts/version.sh           prints 0.1.0
#   scripts/version.sh v0.1.0    also fails unless the tag is v<version>
set -euo pipefail
unset CDPATH
if [[ $# -gt 1 ]]; then
  echo "usage: $0 [v<version>]" >&2
  exit 2
fi
cd "$(dirname "$0")/.."

go_file=internal/version/version.go
blood_file=blood/pkg/version/version.blood
[[ -f "$go_file" ]] || { echo "error: missing $go_file" >&2; exit 1; }
[[ -f "$blood_file" ]] || { echo "error: missing $blood_file" >&2; exit 1; }

version=$(tr -d '\r' < "$go_file" | sed -n 's/^var Version = "\(.*\)"$/\1/p')
[[ -n "$version" ]] || { echo "error: no version in $go_file" >&2; exit 1; }

semver_re='^[0-9]+\.[0-9]+\.[0-9]+(-[0-9A-Za-z-]+(\.[0-9A-Za-z-]+)*)?$'
if [[ ! "$version" =~ $semver_re ]]; then
  echo "error: $go_file has invalid version '$version' (expected X.Y.Z or X.Y.Z-prerelease)" >&2
  exit 1
fi

blood_version=$(tr -d '\r' < "$blood_file" | sed -n 's/^pub fn version() -> str { "\(.*\)" }$/\1/p')
if [[ "$blood_version" != "$version" ]]; then
  echo "error: $blood_file has '${blood_version:-<missing>}', but $go_file has '$version'" >&2
  exit 1
fi

if [[ $# -eq 1 && "$1" != "v$version" ]]; then
  echo "error: the tag is $1, but $go_file has $version. The tag must be v$version." >&2
  exit 1
fi
echo "$version"
