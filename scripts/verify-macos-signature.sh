#!/usr/bin/env bash
# Verify both identities that macOS uses for Planck privacy permissions.
set -euo pipefail
app=${1:?expected a Planck.app path}
team=${2:-}
previous=${3:-}
codesign --verify --deep --strict "$app"
[[ -n "$team" ]] || exit 0
[[ "$team" =~ ^[A-Z0-9]{10}$ ]] || { echo "Invalid Apple team ID" >&2; exit 1; }

# Apple's Developer ID intermediate and Developer ID Application leaf.
verify_part() {
  local path=$1 identifier=$2 requirement old current
  requirement="identifier \"$identifier\" and anchor apple generic and certificate 1[field.1.2.840.113635.100.6.2.6] exists and certificate leaf[field.1.2.840.113635.100.6.1.13] exists and certificate leaf[subject.OU] = \"$team\""
  codesign --verify --strict -R="$requirement" "$app$path"
  if [[ -n "$previous" ]]; then
    old=$(codesign -dr - "$previous$path" 2>&1 | sed -n 's/^designated => //p')
    current=$(codesign -dr - "$app$path" 2>&1 | sed -n 's/^designated => //p')
    if [[ -z "$old" || "$old" != "$current" ]]; then
      echo "Refusing to change the designated requirement for $identifier" >&2
      exit 1
    fi
  fi
}
verify_part "" gg.planck.app
verify_part /Contents/MacOS/planck-host gg.planck.app.host
