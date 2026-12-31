#!/usr/bin/env bash
# Build or install Planck.app from this checkout, for local development.
#
#   scripts/install-macos.sh [--arch arm64|amd64] [--dest PATH] [--identity ID]
#                            [--adhoc] [--launch | --no-launch]
#                            [--bundle PATH] [--sha256 FILE|HEX] [--go]
#
# The default build uses Blood on Apple silicon (for both arm64 and amd64
# bundles). Blood 0.0.22 ships a macos-arm64 compiler only, so on an Intel Mac
# the installer never silently falls back to Go: it installs a verified Intel
# Blood bundle built on Apple silicon (--bundle PATH, PLANCK_APP_BUNDLE, or a
# staged bundle under dist/blood/ or dist/). Pass --go or make install-go to build the
# Go reference explicitly.
#
# The app is built or verified into a temporary directory, verified, and only
# then swapped into --dest (default /Applications/Planck.app). A running copy
# inside --dest is stopped first. --dest /Applications/Planck.app launches the
# app afterwards; --no-launch never does.
#
# Prebuilt Blood bundle (--bundle PATH or PLANCK_APP_BUNDLE):
#   Accepts a Planck.app folder or a .dmg image (for example from
#   scripts/release-blood-macos.sh --arch amd64 on Apple silicon). For a .dmg,
#   a sibling <file>.sha256 is verified automatically if present, or pass
#   --sha256 FILE|HEX (or PLANCK_BUNDLE_SHA256) with a hex digest, a .sha256
#   sidecar or SHA256SUMS.txt. Both executables are checked for the target
#   architecture, system-only dynamic libraries, Blood licences and valid code
#   signatures. An existing Developer ID signature on the bundle is preserved
#   unless a signing override is passed explicitly.
#
# Signing identity, first match wins:
#   --adhoc                              ad hoc signature
#   --identity ID                        a name or hash from `security find-identity`
#   PLANCK_SIGN_IDENTITY                 the same, from the environment
#   PLANCK_SIGN_IDENTITY in .env.local   the same, from a git-ignored file in the repo root
# PLANCK_SIGN_KEYCHAIN optionally points to a keychain file (passed to
# `codesign --keychain` and `security find-identity`) so noninteractive
# SSH/CI installs can sign without modifying the user keychain search list.
# With none of these, a prebuilt bundle keeps a valid Developer ID signature,
# or (for source builds and ad hoc bundles) a single "Developer ID Application"
# identity in the keychain is used. Several is an error. Without one, ad hoc
# signing is allowed only when no team is required. PLANCK_INSTALL_TEAM pins
# the team for both programs. An existing Developer ID install keeps its
# identity.
set -euo pipefail
unset CDPATH
script=$0
[[ "$script" == /* ]] || script=$PWD/$script
if [[ -L "$script" ]]; then
  script=$(perl -MCwd=abs_path -e 'print abs_path(shift) // die "cannot resolve script"' -- "$script")
fi
caller_pwd=$PWD
cd "$(dirname "$script")/.."

resolve_input_path() {
  local p=$1
  case "$p" in
    /*) printf '%s' "$p" ;;
    *)
      if [[ -e "$caller_pwd/$p" ]]; then
        printf '%s' "$caller_pwd/$p"
      else
        printf '%s' "$p"
      fi
      ;;
  esac
}

default_dest=/Applications/Planck.app
host_arch=$(uname -m)
arch=$host_arch
[[ "$arch" == x86_64 ]] && arch=amd64
dest=$default_dest
identity=""
adhoc=0
launch=""
no_launch=0
bundle_path=${PLANCK_APP_BUNDLE:-}
bundle_sha256=${PLANCK_BUNDLE_SHA256:-}
use_go=0

usage() { sed -n '2,/^set -euo/p' "$script" | sed '$d' | sed 's/^# \{0,1\}//'; }
die() { echo "error: $*" >&2; exit 1; }

while [[ $# -gt 0 ]]; do
  case "$1" in
    --arch) arch=${2:?--arch needs arm64 or amd64}; shift 2 ;;
    --dest) dest=${2:?--dest needs a path}; shift 2 ;;
    --identity) identity=${2:?--identity needs a value}; shift 2 ;;
    --adhoc) adhoc=1; shift ;;
    --launch) launch=1; shift ;;
    --no-launch) no_launch=1; shift ;;
    --bundle) bundle_path=${2:?--bundle needs a .app or .dmg path}; shift 2 ;;
    --sha256) bundle_sha256=${2:?--sha256 needs a hex digest or checksum file}; shift 2 ;;
    --go) use_go=1; shift ;;
    -h|--help) usage; exit 0 ;;
    *) echo "unknown option: $1" >&2; usage >&2; exit 2 ;;
  esac
done
[[ "$arch" == arm64 || "$arch" == amd64 ]] || { echo "error: --arch must be arm64 or amd64, not $arch" >&2; exit 2; }
[[ "$(basename "$dest")" == *.app ]] || die "--dest must end in .app: $dest"
if [[ "$use_go" == 1 && -n "$bundle_path" ]]; then
  die "--go cannot be combined with --bundle or PLANCK_APP_BUNDLE"
fi
if [[ "$use_go" == 1 && -n "${PLANCK_BUNDLE_SCRIPT:-}" && "${PLANCK_BUNDLE_SCRIPT}" != *bundle-macos.sh ]]; then
  die "--go cannot be combined with PLANCK_BUNDLE_SCRIPT=$PLANCK_BUNDLE_SCRIPT"
fi
if [[ "$use_go" == 1 && -n "$bundle_sha256" ]]; then
  die "--sha256 is only valid with a prebuilt .dmg bundle"
fi

if [[ -n "$bundle_path" ]]; then
  bundle_path=$(resolve_input_path "$bundle_path")
fi
if [[ -n "$bundle_sha256" && ! "$bundle_sha256" =~ ^[0-9A-Fa-f]{64}$ ]]; then
  bundle_sha256=$(resolve_input_path "$bundle_sha256")
fi

sign_keychain=""
if [[ "$adhoc" == 0 && "$identity" != "-" && -n "${PLANCK_SIGN_KEYCHAIN:-}" ]]; then
  sign_keychain=$(resolve_input_path "$PLANCK_SIGN_KEYCHAIN")
  [[ -f "$sign_keychain" && -r "$sign_keychain" ]] || die "PLANCK_SIGN_KEYCHAIN is not a readable file: $PLANCK_SIGN_KEYCHAIN"
  sign_keychain="$(cd "$(dirname "$sign_keychain")" && pwd -P)/$(basename "$sign_keychain")"
fi

version=$(scripts/version.sh)
lipo_arch=$arch
[[ "$arch" == amd64 ]] && lipo_arch=x86_64

read_app_version() {
  local plist="$1/Contents/Info.plist"
  [[ -f "$plist" ]] || return 1
  if [[ -x /usr/libexec/PlistBuddy ]]; then
    /usr/libexec/PlistBuddy -c "Print :CFBundleShortVersionString" "$plist" 2>/dev/null
  else
    awk '
      /<key>CFBundleShortVersionString<\/key>/ {
        if (match($0, /<string>[^<]*<\/string>/)) {
          print substr($0, RSTART + 8, RLENGTH - 17)
          exit
        }
        want = 1
        next
      }
      want && /<string>/ {
        if (match($0, /<string>[^<]*<\/string>/)) {
          print substr($0, RSTART + 8, RLENGTH - 17)
          exit
        }
      }
    ' "$plist"
  fi
}

find_staged_blood_bundle() {
  local c app_ver
  for c in \
    "dist/blood/planck-$version-macos-$arch.dmg" \
    "dist/planck-$version-macos-$arch.dmg"; do
    if [[ -f "$c" ]]; then
      printf '%s' "$c"
      return 0
    fi
  done
  for c in \
    "dist/blood/macos-$arch/Planck.app" \
    "dist/macos-$arch/Planck.app"; do
    if [[ -d "$c" && -s "$c/Contents/Resources/licenses/Blood.txt" ]]; then
      app_ver=$(read_app_version "$c" || true)
      if [[ "$app_ver" == "$version" ]]; then
        printf '%s' "$c"
        return 0
      fi
    fi
  done
  return 1
}

mode=build
bundle=${PLANCK_BUNDLE_SCRIPT:-scripts/bundle-blood-macos.sh}
if [[ "$use_go" == 1 ]]; then
  mode=build
  bundle=scripts/bundle-macos.sh
elif [[ -n "$bundle_path" ]]; then
  mode=prebuilt
elif [[ "$bundle" == *bundle-macos.sh ]]; then
  die "use --go to build the Go reference"
elif [[ "$host_arch" != arm64 ]]; then
  if bundle_path=$(find_staged_blood_bundle); then
    mode=prebuilt
    echo "==> Intel Mac: using staged Blood bundle $bundle_path"
  else
    cat >&2 <<EOF
error: Blood 0.0.22 ships a macos-arm64 compiler only, so this Intel Mac cannot compile Blood from source directly.
Install a verified Intel Blood bundle built on Apple silicon instead:
  scripts/install-macos.sh --bundle /path/to/planck-$version-macos-amd64.dmg
  scripts/install-macos.sh --bundle /path/to/Planck.app
(or stage it at dist/blood/planck-$version-macos-amd64.dmg or dist/blood/macos-amd64/Planck.app).
To opt in to the Go reference build explicitly:
  scripts/install-macos.sh --go   (or: make install-go)
EOF
    exit 1
  fi
fi

if [[ "$mode" != prebuilt && -n "$bundle_sha256" ]]; then
  die "--sha256 is only valid with a prebuilt .dmg bundle"
fi

if [[ "$dest" != /* ]]; then
  dest="$caller_pwd/$dest"
fi
dest_dir=$(dirname "$dest")
[[ -d "$dest_dir" ]] && dest_dir=$(cd "$dest_dir" && pwd -P)
dest="$dest_dir/$(basename "$dest")"
if [[ -L "$dest" ]]; then
  [[ -d "$dest" ]] || die "destination is a dangling or invalid symlink: $dest"
  dest=$(perl -MCwd=abs_path -e 'print abs_path(shift) // die "cannot resolve destination"' -- "$dest")
  [[ "$dest" == *.app ]] || die "destination symlink must point to an .app: $dest"
  dest_dir=$(dirname "$dest")
fi
if [[ -z "$launch" ]]; then
  [[ "$dest" == "$default_dest" ]] && launch=1 || launch=0
fi
[[ "$no_launch" == 1 ]] && launch=0

# Reads PLANCK_SIGN_IDENTITY from .env.local as data; the file is never sourced.
env_local_identity() {
  [[ -f .env.local ]] || return 0
  local line value=""
  while IFS= read -r line || [[ -n "$line" ]]; do
    line=${line%$'\r'}
    if [[ "$line" =~ ^[[:space:]]*(export[[:space:]]+)?PLANCK_SIGN_IDENTITY[[:space:]]*=[[:space:]]*(.*)$ ]]; then
      value=${BASH_REMATCH[2]}
      if [[ "$value" =~ ^\"([^\"]*)\"[[:space:]]*(#.*)?$ || "$value" =~ ^\'([^\']*)\'[[:space:]]*(#.*)?$ ]]; then
        value=${BASH_REMATCH[1]}
      else
        [[ "$value" =~ ^([^#]*)# ]] && value=${BASH_REMATCH[1]}
        value=${value%"${value##*[![:space:]]}"}
      fi
    fi
  done < .env.local
  printf '%s' "$value"
}

find_keychain_identity() {
  local found=() name cmd=(security find-identity -v -p codesigning)
  [[ -n "$sign_keychain" ]] && cmd+=("$sign_keychain")
  while IFS= read -r name; do
    [[ -n "$name" ]] && found+=("$name")
  done < <("${cmd[@]}" 2>/dev/null | sed -n 's/^[^"]*"\(Developer ID Application:[^"]*\)".*/\1/p' | sort -u)
  if [[ ${#found[@]} -eq 1 ]]; then
    identity=${found[0]}
    echo "==> signing with the only Developer ID Application identity: $identity"
  elif [[ ${#found[@]} -gt 1 ]]; then
    echo "error: ${#found[@]} Developer ID Application identities found, and none was chosen:" >&2
    printf '  %s\n' "${found[@]}" >&2
    echo "Set PLANCK_SIGN_IDENTITY (in the environment or in .env.local), pass --identity \"...\", or pass --adhoc." >&2
    exit 1
  else
    identity="-"
  fi
}

verify_dmg_sha256() {
  local dmg=$1 spec=$2 want="" got name line h f
  name=$(basename "$dmg")
  if [[ "$spec" =~ ^[0-9A-Fa-f]{64}$ ]]; then
    want=$(printf '%s' "$spec" | tr '[:upper:]' '[:lower:]')
  elif [[ -f "$spec" ]]; then
    while IFS= read -r line || [[ -n "$line" ]]; do
      line=${line%$'\r'}
      [[ -n "$line" ]] || continue
      if [[ "$line" =~ ^([0-9A-Fa-f]{64})[[:space:]]+\*?(.+)$ ]]; then
        h=$(printf '%s' "${BASH_REMATCH[1]}" | tr '[:upper:]' '[:lower:]')
        f=${BASH_REMATCH[2]}
        if [[ "$f" == "$name" || "$(basename "$f")" == "$name" ]]; then
          want=$h
          break
        fi
      fi
    done < "$spec"
    [[ -n "$want" ]] || die "$spec has no SHA-256 entry for $name"
  else
    die "--sha256 must be a 64-character hex digest or an existing checksum file: $spec"
  fi
  got=$(shasum -a 256 < "$dmg" | awk '{print tolower($1)}')
  [[ "$got" == "$want" ]] || die "SHA-256 mismatch for $dmg (got $got, want $want)"
  echo "==> SHA-256 ok: $name"
}

verify_prebuilt_blood_app() {
  local app=$1 program file archs libraries commands
  [[ -f "$app/Contents/Info.plist" ]] || die "$app is missing Contents/Info.plist"
  [[ -s "$app/Contents/Resources/licenses/Blood.txt" ]] || die "$app is not a Blood bundle (missing Contents/Resources/licenses/Blood.txt); pass --go for the Go reference build"
  for program in planck-client planck-host; do
    file="$app/Contents/MacOS/$program"
    [[ -x "$file" ]] || die "$app is missing executable Contents/MacOS/$program"
    archs=$(lipo -archs "$file")
    if ! grep -qw "$lipo_arch" <<< "$archs"; then
      die "$program in $app has arch '$archs', want '$lipo_arch'"
    fi
    libraries=$(otool -arch "$lipo_arch" -L "$file") || die "cannot inspect libraries of $file"
    commands=$(otool -arch "$lipo_arch" -l "$file") || die "cannot inspect load commands of $file"
    if tail -n +2 <<< "$libraries" | grep -vE '^[[:space:]]+(/System/Library/|/usr/lib/)'; then
      die "$program in $app loads libraries that are not part of macOS"
    fi
    if grep -A 2 LC_RPATH <<< "$commands"; then
      die "$program in $app looks for libraries in a private folder"
    fi
  done
  codesign --verify --deep --strict "$app" || die "existing signature on $app is invalid"
}

resign_app() {
  local app=$1 id=$2 ent=packaging/macos/Planck.entitlements
  local sign=(codesign --force --options runtime -s "$id")
  if [[ "$id" != "-" ]]; then
    sign+=(--timestamp)
    [[ -n "$sign_keychain" ]] && sign+=(--keychain "$sign_keychain")
  fi
  echo "==> sign staged bundle ($id)"
  "${sign[@]}" --identifier gg.planck.app.host "$app/Contents/MacOS/planck-host"
  "${sign[@]}" --entitlements "$ent" --identifier gg.planck.app "$app"
}

team=${PLANCK_INSTALL_TEAM:-}
previous=""
if [[ -e "$dest" ]]; then
  # The ordinary install commands must also preserve the mini's approval.
  # An explicitly ad hoc development copy has no stable team to preserve.
  info=$(codesign -dv "$dest" 2>&1) || die "cannot read the signature of $dest"
  if ! grep -qx 'Signature=adhoc' <<< "$info"; then
    installed_team=$(sed -n 's/^TeamIdentifier=//p' <<< "$info")
    [[ -n "$installed_team" ]] || die "cannot determine the team of $dest"
    [[ -z "$team" || "$team" == "$installed_team" ]] || die "$dest belongs to another team"
    team=$installed_team
    previous=$dest
  fi
fi

explicit_sign=0
if [[ "$adhoc" == 1 ]]; then
  identity="-"
  explicit_sign=1
  echo "==> signing ad hoc (--adhoc)"
elif [[ -n "$identity" ]]; then
  explicit_sign=1
  echo "==> signing identity from --identity: $identity"
elif [[ -n "${PLANCK_SIGN_IDENTITY:-}" ]]; then
  identity=$PLANCK_SIGN_IDENTITY
  explicit_sign=1
  echo "==> signing identity from PLANCK_SIGN_IDENTITY: $identity"
elif [[ -n "$(env_local_identity)" ]]; then
  identity=$(env_local_identity)
  explicit_sign=1
  echo "==> signing identity from .env.local: $identity"
elif [[ "$mode" == build ]]; then
  find_keychain_identity
  if [[ "$identity" == "-" ]]; then
    echo "warning: no Developer ID Application identity found; signing ad hoc." >&2
  fi
fi

if [[ "$mode" == build && "$identity" == "-" && -n "$team" ]]; then
  die "a Developer ID Application identity for team $team is required. Use --dest for isolated ad hoc builds."
fi
if [[ "$mode" == prebuilt && "$explicit_sign" == 1 && "$identity" == "-" && -n "$team" ]]; then
  die "a Developer ID Application identity for team $team is required. Use --dest for isolated ad hoc builds."
fi

stage=$(mktemp -d "${TMPDIR:-/tmp}/planck-install.XXXXXX")
new="$dest_dir/.Planck.new.$$.app"
old="$dest_dir/.Planck.app.old.$$"
dmg_mount=""
cleanup() {
  if [[ -n "$dmg_mount" ]]; then
    if hdiutil detach "$dmg_mount" >/dev/null 2>&1 || hdiutil detach "$dmg_mount" -force >/dev/null 2>&1; then
      dmg_mount=""
    else
      echo "warning: could not detach $dmg_mount; leaving staging directory $stage intact" >&2
      rm -rf "$new"
      return
    fi
  fi
  rm -rf "$stage" "$new"
}
trap cleanup EXIT

if [[ "$mode" == prebuilt ]]; then
  [[ -e "$bundle_path" ]] || die "bundle not found: $bundle_path"
  built="$stage/Planck.app"
  if [[ -f "$bundle_path" && "$bundle_path" == *.dmg ]]; then
    sha_spec=$bundle_sha256
    if [[ -z "$sha_spec" && -f "$bundle_path.sha256" ]]; then
      sha_spec="$bundle_path.sha256"
    fi
    if [[ -n "$sha_spec" ]]; then
      verify_dmg_sha256 "$bundle_path" "$sha_spec"
    fi
    echo "==> verify disk image $bundle_path"
    hdiutil verify -nocache "$bundle_path" >/dev/null
    mount_point="$stage/dmg-mount"
    mkdir -p "$mount_point"
    hdiutil attach -nobrowse -readonly -mountpoint "$mount_point" "$bundle_path" >/dev/null
    dmg_mount="$mount_point"
    [[ -d "$dmg_mount/Planck.app" ]] || die "$bundle_path does not contain Planck.app"
    ditto "$dmg_mount/Planck.app" "$built"
    if hdiutil detach "$dmg_mount" >/dev/null 2>&1 || hdiutil detach "$dmg_mount" -force >/dev/null 2>&1; then
      dmg_mount=""
    fi
  elif [[ -d "$bundle_path" && "$(basename "$bundle_path")" == *.app ]]; then
    [[ -z "$bundle_sha256" ]] || die "--sha256 is only valid with a .dmg bundle"
    ditto "$bundle_path" "$built"
  else
    die "--bundle must be a Planck.app directory or a .dmg disk image: $bundle_path"
  fi

  echo "==> verify Blood bundle ($arch)"
  verify_prebuilt_blood_app "$built"

  if [[ "$explicit_sign" == 1 ]]; then
    resign_app "$built" "$identity"
  else
    built_info=$(codesign -dv "$built" 2>&1) || die "cannot read the signature of $built"
    if grep -qx 'Signature=adhoc' <<< "$built_info"; then
      find_keychain_identity
      if [[ "$identity" != "-" ]]; then
        resign_app "$built" "$identity"
      elif [[ -n "$team" ]]; then
        die "a Developer ID Application identity for team $team is required (or pass a bundle already signed by team $team). Use --dest for isolated ad hoc builds."
      else
        echo "warning: installing ad hoc signed bundle (no Developer ID Application identity found)." >&2
      fi
    else
      built_team=$(sed -n 's/^TeamIdentifier=//p' <<< "$built_info")
      echo "==> preserving existing bundle signature${built_team:+ (team $built_team)}"
    fi
  fi
  installed_version=$(read_app_version "$built" || true)
  [[ -n "$installed_version" ]] || installed_version=$version
else
  if [[ "$identity" != "-" && -n "$sign_keychain" ]]; then
    PLANCK_SIGN_KEYCHAIN="$sign_keychain" PLANCK_SIGN_IDENTITY="$identity" PLANCK_DIST_DIR="$stage" "$bundle" --arch "$arch"
  else
    PLANCK_SIGN_KEYCHAIN="" PLANCK_SIGN_IDENTITY="$identity" PLANCK_DIST_DIR="$stage" "$bundle" --arch "$arch"
  fi
  built="$stage/macos-$arch/Planck.app"
  if [[ "$use_go" == 0 && ! -s "$built/Contents/Resources/licenses/Blood.txt" ]]; then
    die "$bundle did not produce a Blood bundle"
  fi
  installed_version=$version
fi

echo "==> verify staged bundle"
codesign --verify --deep --strict "$built"
mkdir -p "$dest_dir"
ditto "$built" "$new"
scripts/verify-macos-signature.sh "$new" "$team" "$previous"

# Only processes whose executable is inside --dest are stopped.
running_pids() {
  ps -axo pid=,comm= | PREFIX="$dest/Contents/" awk '{ pid=$1; sub(/^ *[0-9]+ +/, ""); if (index($0, ENVIRON["PREFIX"]) == 1) print pid }'
}
pids=$(running_pids)
if [[ -n "$pids" ]]; then
  echo "==> stopping running $dest"
  # shellcheck disable=SC2086
  kill $pids 2>/dev/null || true
  for _ in $(seq 1 50); do
    [[ -z "$(running_pids)" ]] && break
    sleep 0.1
  done
  pids=$(running_pids)
  # shellcheck disable=SC2086
  [[ -z "$pids" ]] || kill -9 $pids 2>/dev/null || true
fi

echo "==> install $dest"
had_old=0
if [[ -e "$dest" ]]; then
  mv "$dest" "$old"
  had_old=1
fi
if ! mv "$new" "$dest"; then
  [[ "$had_old" == 1 ]] && mv "$old" "$dest"
  die "could not move the new app to $dest; the previous app was restored"
fi

if ! scripts/verify-macos-signature.sh "$dest" "$team"; then
  rm -rf "$dest"
  if [[ "$had_old" == 1 ]]; then
    mv "$old" "$dest"
    die "verification of the installed app failed; the previous app was restored"
  fi
  die "verification of the installed app failed; it was removed"
fi
rm -rf "$old"
echo "==> installed and verified: $dest ($installed_version, darwin/$arch)"
if [[ "$launch" == 1 ]]; then
  echo "==> launching"
  open "$dest"
fi
