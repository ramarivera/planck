#!/usr/bin/env bash
# Copy the licences of what a Blood release contains, besides Planck's own
# LICENSE, to a folder. The libraries of scripts/build-blood-deps.sh bring
# theirs along.
#
#   scripts/blood-licenses.sh <blood toolchain folder> <output folder>
set -euo pipefail
cd "$(dirname "$0")/.."
toolchain=${1:?usage: $0 <blood toolchain folder> <output folder>}
out=${2:?usage: $0 <blood toolchain folder> <output folder>}
mkdir -p "$out"
cp "$toolchain/LICENSE" "$out/Blood.txt"
cp "$toolchain/THIRD-PARTY-NOTICES.md" "$out/Blood-third-party-notices.md"
cp "$toolchain/UNICODE-LICENSE.txt" "$out/Blood-Unicode.txt"
cp third_party/mygo/LICENSE "$out/MyGo.txt"
cp assets/fonts/OFL-Archivo.txt "$out/Archivo-font.txt"
cp assets/fonts/OFL-MartianMono.txt "$out/Martian-Mono-font.txt"
if [[ "$(uname -s)" == Linux ]]; then
  cp packaging/licenses/wgpu-native-29.0.1.1.txt packaging/licenses/wayland-protocols.txt "$out/"
fi
