#!/usr/bin/env bash
# Copy the licences of what a Blood release contains, besides Planck's own
# LICENSE, to a folder. The libraries of scripts/build-blood-deps.sh bring
# theirs along.
#
#   scripts/blood-licenses.sh <blood toolchain folder> <output folder>
#
# Accepts either the Blood toolchain root (containing LICENSE,
# THIRD-PARTY-NOTICES.md and UNICODE-LICENSE.txt), a <toolchain>/bin folder, or
# a bin folder whose blood executable symlinks into the toolchain.
set -euo pipefail
caller_pwd=$PWD
repo=$(cd "$(dirname "$0")/.." && pwd -P)

if [[ $# -ne 2 ]]; then
  echo "usage: $0 <blood toolchain folder> <output folder>" >&2
  exit 2
fi

abs_from_caller() {
  local p=$1
  case "$p" in
    /*) printf '%s\n' "$p" ;;
    *) printf '%s/%s\n' "$caller_pwd" "$p" ;;
  esac
}

resolve_path() {
  local target=$1 dir link hops=0
  while [[ -L "$target" ]]; do
    hops=$((hops + 1))
    if [[ $hops -gt 40 ]]; then
      echo "error: too many symlinks resolving $1" >&2
      return 1
    fi
    dir=$(cd -P -- "$(dirname -- "$target")" && pwd -P)
    link=$(readlink -- "$target")
    case "$link" in
      /*) target=$link ;;
      *) target="$dir/$link" ;;
    esac
  done
  if [[ -d "$target" ]]; then
    (cd -P -- "$target" && pwd -P)
  else
    dir=$(cd -P -- "$(dirname -- "$target")" && pwd -P)
    printf '%s/%s\n' "$dir" "$(basename -- "$target")"
  fi
}

toolchain_arg=$(abs_from_caller "$1")
out=$(abs_from_caller "$2")

[[ -d "$toolchain_arg" ]] || { echo "error: Blood toolchain folder not found: $1" >&2; exit 1; }
toolchain_phys=$(resolve_path "$toolchain_arg")

candidates=()
add_candidate() {
  local cand=$1 existing
  [[ -d "$cand" ]] || return 0
  if [[ ${#candidates[@]} -gt 0 ]]; then
    for existing in "${candidates[@]}"; do
      [[ "$existing" == "$cand" ]] && return 0
    done
  fi
  candidates+=("$cand")
}

add_candidate "$toolchain_phys"
if [[ "$(basename -- "$toolchain_phys")" == bin ]]; then
  add_candidate "$(dirname -- "$toolchain_phys")"
fi
for bin_name in blood blood.exe; do
  if [[ -e "$toolchain_phys/$bin_name" ]]; then
    bin_real=$(resolve_path "$toolchain_phys/$bin_name")
    bin_dir=$(dirname -- "$bin_real")
    add_candidate "$bin_dir"
    if [[ "$(basename -- "$bin_dir")" == bin ]]; then
      add_candidate "$(dirname -- "$bin_dir")"
    fi
  fi
done

blood_files=(LICENSE THIRD-PARTY-NOTICES.md UNICODE-LICENSE.txt)

count_present() {
  local dir=$1 count=0 f
  for f in "${blood_files[@]}"; do
    [[ -f "$dir/$f" && -r "$dir/$f" ]] && count=$((count + 1))
  done
  printf '%d\n' "$count"
}

toolchain=""
best_dir=$toolchain_phys
best_count=-1
for cand in "${candidates[@]}"; do
  c=$(count_present "$cand")
  if [[ $c -eq ${#blood_files[@]} ]]; then
    toolchain=$cand
    break
  fi
  if [[ $c -gt $best_count ]]; then
    best_count=$c
    best_dir=$cand
  fi
done

if [[ -z "$toolchain" ]]; then
  missing=()
  for f in "${blood_files[@]}"; do
    [[ -f "$best_dir/$f" && -r "$best_dir/$f" ]] || missing+=("$best_dir/$f")
  done
  echo "error: Blood toolchain folder '$1' is missing required licence file(s):" >&2
  printf '  %s\n' "${missing[@]}" >&2
  if [[ ${#candidates[@]} -gt 1 ]]; then
    echo "searched:" >&2
    printf '  %s\n' "${candidates[@]}" >&2
  fi
  exit 1
fi

cd "$repo"
repo_files=(
  third_party/mygo/LICENSE
  assets/fonts/OFL-Archivo.txt
  assets/fonts/OFL-MartianMono.txt
)
if [[ "$(uname -s)" == Linux ]]; then
  repo_files+=(
    packaging/licenses/wgpu-native-29.0.1.1.txt
    packaging/licenses/wayland-protocols.txt
  )
fi

missing_repo=()
for f in "${repo_files[@]}"; do
  [[ -f "$f" && -r "$f" ]] || missing_repo+=("$repo/$f")
done
if [[ ${#missing_repo[@]} -gt 0 ]]; then
  echo "error: missing required repository licence file(s):" >&2
  printf '  %s\n' "${missing_repo[@]}" >&2
  exit 1
fi

mkdir -p "$out"
cp -f "$toolchain/LICENSE" "$out/Blood.txt"
cp -f "$toolchain/THIRD-PARTY-NOTICES.md" "$out/Blood-third-party-notices.md"
cp -f "$toolchain/UNICODE-LICENSE.txt" "$out/Blood-Unicode.txt"
cp -f third_party/mygo/LICENSE "$out/MyGo.txt"
cp -f assets/fonts/OFL-Archivo.txt "$out/Archivo-font.txt"
cp -f assets/fonts/OFL-MartianMono.txt "$out/Martian-Mono-font.txt"
if [[ "$(uname -s)" == Linux ]]; then
  cp -f packaging/licenses/wgpu-native-29.0.1.1.txt packaging/licenses/wayland-protocols.txt "$out/"
fi
