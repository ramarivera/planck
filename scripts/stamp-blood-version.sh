#!/usr/bin/env bash
# Stamp the commit and build date into a copy of the Blood source.
#
#   scripts/stamp-blood-version.sh <source copy> [commit] [build date]
#
# Blood has no -ldflags -X, so this rewrites the two strings in the copy's
# blood/pkg/version/stamp.blood. Without values it takes this checkout's
# commit (12 characters) and the time now, like the Go bundle scripts. It
# refuses to change the checkout itself. It prints the text -version will show.
#
# As in the Go bundle scripts, PLANCK_OFFICIAL_BUILD=1 marks a published build,
# and PLANCK_TELEMETRY_APP_ID is the TelemetryDeck App ID of the official app.
# Without that ID the programs send no telemetry.
set -euo pipefail
repo=$(cd "$(dirname "$0")/.." && pwd -P)
[[ $# -ge 1 && $# -le 3 ]] || { echo "usage: $0 <source copy> [commit] [build date]" >&2; exit 2; }
copy=$(cd "$1" && pwd -P)
[[ "$copy" != "$repo" ]] || { echo "error: stamp a copy of the source, not the checkout" >&2; exit 1; }
commit=${2:-$(git -C "$repo" rev-parse --short=12 HEAD 2>/dev/null || echo unknown)}
build_date=${3:-$(date -u +%Y-%m-%dT%H:%M:%SZ)}
[[ "$commit" =~ ^[0-9A-Za-z._-]+$ ]] || { echo "error: bad commit '$commit'" >&2; exit 1; }
[[ "$build_date" =~ ^[0-9]{4}-[0-9]{2}-[0-9]{2}T[0-9]{2}:[0-9]{2}:[0-9]{2}Z$ ]] || { echo "error: bad build date '$build_date'" >&2; exit 1; }

version=$("$repo/scripts/version.sh")
grep -qF "pub fn version() -> str { \"$version\" }" "$copy/blood/pkg/version/version.blood" ||
  { echo "error: blood/pkg/version/version.blood does not have $version, the version in internal/version/version.go" >&2; exit 1; }

official=
[[ "${PLANCK_OFFICIAL_BUILD:-}" != 1 ]] || official=1
app_id=${PLANCK_TELEMETRY_APP_ID:-}
[[ "$app_id" =~ ^[0-9A-Za-z-]*$ ]] || { echo "error: PLANCK_TELEMETRY_APP_ID is not an App ID" >&2; exit 1; }

stamp="$copy/blood/pkg/version/stamp.blood"
sed -e "s/^const COMMIT: str = \".*\"\$/const COMMIT: str = \"$commit\"/" \
    -e "s/^const BUILD_DATE: str = \".*\"\$/const BUILD_DATE: str = \"$build_date\"/" \
    -e "s/^const OFFICIAL: str = \".*\"\$/const OFFICIAL: str = \"$official\"/" "$stamp" > "$stamp.new"
mv "$stamp.new" "$stamp"
grep -qxF "const COMMIT: str = \"$commit\"" "$stamp" && grep -qxF "const BUILD_DATE: str = \"$build_date\"" "$stamp" &&
  grep -qxF "const OFFICIAL: str = \"$official\"" "$stamp" ||
  { echo "error: $stamp has no COMMIT, BUILD_DATE and OFFICIAL lines to stamp" >&2; exit 1; }
stamp="$copy/blood/pkg/telemetry/stamp.blood"
sed "s/^const APP_ID: str = \".*\"\$/const APP_ID: str = \"$app_id\"/" "$stamp" > "$stamp.new"
mv "$stamp.new" "$stamp"
grep -qxF "const APP_ID: str = \"$app_id\"" "$stamp" || { echo "error: $stamp has no APP_ID line to stamp" >&2; exit 1; }
echo "$version ($commit, $build_date)"
