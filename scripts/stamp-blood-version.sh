#!/usr/bin/env bash
# Stamp the commit, build date, official flag, and TelemetryDeck App ID into a
# copy of the Blood source.
#
#   scripts/stamp-blood-version.sh <source copy> [commit] [build date]
#
# Blood has no -ldflags -X, so this rewrites COMMIT, BUILD_DATE and OFFICIAL in
# the copy's blood/pkg/version/stamp.blood and APP_ID in
# blood/pkg/telemetry/stamp.blood. Without values it takes this checkout's
# commit (12 characters) and the time now, like the Go bundle scripts. It
# refuses to change the checkout itself. It prints the text -version will show.
#
# As in the Go bundle scripts, PLANCK_OFFICIAL_BUILD=1 marks a published build,
# and PLANCK_TELEMETRY_APP_ID is the TelemetryDeck App ID of the official app.
# Without that ID the programs send no telemetry.
set -euo pipefail
unset CDPATH
repo=$(cd "$(dirname "$0")/.." && pwd -P)
[[ $# -ge 1 && $# -le 3 ]] || { echo "usage: $0 <source copy> [commit] [build date]" >&2; exit 2; }
[[ -d "$1" ]] || { echo "error: source copy directory not found: $1" >&2; exit 1; }
copy=$(cd "$1" && pwd -P)
[[ "$copy" != "$repo" ]] || { echo "error: stamp a copy of the source, not the checkout" >&2; exit 1; }

copy_version_file="$copy/blood/pkg/version/version.blood"
version_stamp="$copy/blood/pkg/version/stamp.blood"
telemetry_stamp="$copy/blood/pkg/telemetry/stamp.blood"
for f in "$copy_version_file" "$version_stamp" "$telemetry_stamp"; do
  [[ -f "$f" ]] || { echo "error: missing $f" >&2; exit 1; }
done
if [[ "$version_stamp" -ef "$repo/blood/pkg/version/stamp.blood" ||
      "$telemetry_stamp" -ef "$repo/blood/pkg/telemetry/stamp.blood" ]]; then
  echo "error: stamp a copy of the source, not the checkout" >&2
  exit 1
fi

commit=${2:-$(git -C "$repo" rev-parse --short=12 HEAD 2>/dev/null || echo unknown)}
build_date=${3:-$(date -u +%Y-%m-%dT%H:%M:%SZ)}
commit_re='^[0-9A-Za-z._-]+$'
date_re='^[0-9]{4}-[0-9]{2}-[0-9]{2}T[0-9]{2}:[0-9]{2}:[0-9]{2}Z$'
[[ "$commit" =~ $commit_re ]] || { echo "error: bad commit '$commit'" >&2; exit 1; }
[[ "$build_date" =~ $date_re ]] || { echo "error: bad build date '$build_date'" >&2; exit 1; }

version=$("$repo/scripts/version.sh")
copy_version=$(tr -d '\r' < "$copy_version_file" | sed -n 's/^pub fn version() -> str { "\(.*\)" }$/\1/p')
if [[ "$copy_version" != "$version" ]]; then
  echo "error: $copy_version_file has '${copy_version:-<missing>}', expected '$version' from internal/version/version.go" >&2
  exit 1
fi

official=
[[ "${PLANCK_OFFICIAL_BUILD:-}" != 1 ]] || official=1
app_id=${PLANCK_TELEMETRY_APP_ID:-}
app_id_re='^[0-9A-Za-z-]*$'
[[ "$app_id" =~ $app_id_re ]] || { echo "error: PLANCK_TELEMETRY_APP_ID is not an App ID" >&2; exit 1; }

tmp_version=$(mktemp "${version_stamp}.XXXXXX")
tmp_telemetry=$(mktemp "${telemetry_stamp}.XXXXXX")
cleanup() {
  rm -f -- "$tmp_version" "$tmp_telemetry"
}
trap cleanup EXIT

tr -d '\r' < "$version_stamp" | sed \
    -e "s/^const COMMIT: str = \".*\"\$/const COMMIT: str = \"$commit\"/" \
    -e "s/^const BUILD_DATE: str = \".*\"\$/const BUILD_DATE: str = \"$build_date\"/" \
    -e "s/^const OFFICIAL: str = \".*\"\$/const OFFICIAL: str = \"$official\"/" > "$tmp_version"
if ! grep -qxF -- "const COMMIT: str = \"$commit\"" "$tmp_version" ||
   ! grep -qxF -- "const BUILD_DATE: str = \"$build_date\"" "$tmp_version" ||
   ! grep -qxF -- "const OFFICIAL: str = \"$official\"" "$tmp_version"; then
  echo "error: $version_stamp has no COMMIT, BUILD_DATE and OFFICIAL lines to stamp" >&2
  exit 1
fi

tr -d '\r' < "$telemetry_stamp" | sed \
    -e "s/^const APP_ID: str = \".*\"\$/const APP_ID: str = \"$app_id\"/" > "$tmp_telemetry"
if ! grep -qxF -- "const APP_ID: str = \"$app_id\"" "$tmp_telemetry"; then
  echo "error: $telemetry_stamp has no APP_ID line to stamp" >&2
  exit 1
fi

mv "$tmp_version" "$version_stamp"
mv "$tmp_telemetry" "$telemetry_stamp"
echo "$version ($commit, $build_date)"
