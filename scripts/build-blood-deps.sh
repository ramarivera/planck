#!/usr/bin/env bash
# Build the libraries a Blood release links into planck-client and
# planck-host, and print the folder they are in.
#
#   scripts/build-blood-deps.sh [--arch arm64|amd64|x86_64|aarch64]
#
# OpenSSL, ngtcp2 and Opus are built from pinned sources as static libraries,
# and Linux gets wgpu-native's published static library. A release then needs
# no library from Homebrew, the distribution's package build or a toolbox
# folder. Copies of those would not do: Homebrew's need the macOS version of
# the build machine, and a distribution may compile its own for newer CPUs.
# On Apple silicon macOS, --arch amd64 (or x86_64) cross-builds the x86_64
# static libraries for Intel Mac bundles.
#
# The result is kept in ${PLANCK_DEPS_ROOT:-~/.local/share/toolbox/planck}/
# blood-deps-<os>-<arch>-<hash of this script> and reused. Linux adds the
# glibc version, because the libraries need that one or a later one. It has include/,
# lib/ and licenses/. BLOOD_JOBS sets the number of compile jobs.
set -euo pipefail

openssl=4.1.1
openssl_sha=cb6a1080edd2f71fd0cf785d57df479fe67998aa166151f407cb50e50db8fc62
ngtcp2=1.26.0
ngtcp2_sha=85174d674e7f8fd911a827c6e483fd417b21b1f54d7853dac464cee446c8d35f
opus=1.6.1
opus_sha=6ffcb593207be92584df15b32466ed64bbec99109f007c82205f0194572411a1
wgpu=29.0.1.1
# shellcheck disable=SC2034
wgpu_sha_x86_64=95a4d90c071005a98d03eab348beaa6b07e16eb00d1dcdb9f8348f75eb97ec5a
# shellcheck disable=SC2034
wgpu_sha_aarch64=015fcdf1dbae82e614a783cc38017e5399ae0927a889fe9b69c9b664bc61b47a
macos_min=14.0 # LSMinimumSystemVersion in packaging/macos/Info.plist

self=$(cd "$(dirname "$0")" && pwd)/$(basename "$0")
sha256() { if command -v sha256sum >/dev/null; then sha256sum "$1"; else shasum -a 256 "$1"; fi | cut -d' ' -f1; }
os=$(uname -s | tr '[:upper:]' '[:lower:]')
host_arch=$(uname -m)
[[ "$host_arch" == arm64 && "$os" == linux ]] && host_arch=aarch64
arch=$host_arch
while [[ $# -gt 0 ]]; do
  case "$1" in
    --arch) arch=${2:?--arch needs a value}; shift 2 ;;
    -h|--help) sed -n '2,/^set -euo/p' "$0" | sed '$d' | sed 's/^# \{0,1\}//'; exit 0 ;;
    *) echo "usage: $0 [--arch arm64|amd64|x86_64|aarch64]" >&2; exit 2 ;;
  esac
done
case "$os-$arch" in
  linux-arm64) arch=aarch64 ;;
  linux-amd64) arch=x86_64 ;;
  darwin-amd64) arch=x86_64 ;;
  darwin-aarch64) arch=arm64 ;;
esac
if [[ "$os" == linux && "$arch" != "$host_arch" ]]; then
  echo "error: Linux Blood release libraries must be built natively ($host_arch, not $arch)" >&2
  exit 1
fi
case "$os-$arch" in
  linux-x86_64) target=linux-x86_64 ;;
  linux-aarch64) target=linux-aarch64 ;;
  darwin-arm64) target=darwin64-arm64-cc ;;
  darwin-x86_64) target=darwin64-x86_64-cc ;;
  *) echo "error: no Blood release libraries for $os $arch" >&2; exit 1 ;;
esac

root=${PLANCK_DEPS_ROOT:-"$HOME/.local/share/toolbox/planck"}
libc=""
[[ "$os" == linux ]] && libc="-$(getconf GNU_LIBC_VERSION | tr ' ' '-')"
prefix="$root/blood-deps-$os-$arch$libc-$(sha256 "$self" | cut -c1-12)"
if [[ -f "$prefix/.complete" ]]; then
  echo "$prefix"
  exit 0
fi

mkdir -p "$root"
work=$(mktemp -d "$root/.blood-deps.XXXXXX")
cleanup() {
  local pids
  pids=$(jobs -p)
  # shellcheck disable=SC2086
  [[ -z "$pids" ]] || { kill $pids 2>/dev/null || true; wait || true; }
  rm -rf -- "$work"
}
trap cleanup EXIT
exec 3>&1 1>&2
jobs=${BLOOD_JOBS:-4}
# Headers and archives go to a private stage first, so an interrupted build
# never leaves a folder that looks complete.
stage="$work/out"
mkdir -p "$stage/include" "$stage/lib" "$stage/licenses"

fetch() { # url sha256 file
  echo "==> fetch $1"
  curl -fsSL --retry 3 -o "$work/$3" "$1"
  [[ "$(sha256 "$work/$3")" == "$2" ]] || { echo "error: $1 does not have the pinned SHA-256" >&2; exit 1; }
}
fetch "https://github.com/openssl/openssl/releases/download/openssl-$openssl/openssl-$openssl.tar.gz" "$openssl_sha" openssl.tgz &
fetch "https://github.com/ngtcp2/ngtcp2/releases/download/v$ngtcp2/ngtcp2-$ngtcp2.tar.gz" "$ngtcp2_sha" ngtcp2.tgz &
fetch "https://downloads.xiph.org/releases/opus/opus-$opus.tar.gz" "$opus_sha" opus.tgz &
if [[ "$os" == linux ]]; then
  wgpu_sha="wgpu_sha_$arch"
  fetch "https://github.com/gfx-rs/wgpu-native/releases/download/v$wgpu/wgpu-linux-$arch-release.zip" "${!wgpu_sha}" wgpu.zip &
fi
for job in $(jobs -p); do wait "$job"; done
for lib in openssl ngtcp2 opus; do
  mkdir "$work/$lib"
  tar -xzf "$work/$lib.tgz" -C "$work/$lib" --strip-components=1
done

export CFLAGS="-O2 -fPIC"
autoconf_args=()
autoconf_env=()
if [[ "$os" == darwin ]]; then
  export MACOSX_DEPLOYMENT_TARGET=$macos_min
  syslibs=""
  if [[ "$arch" != "$host_arch" ]]; then
    autoconf_args+=(--host="$arch-apple-darwin")
    autoconf_env=(CC="/usr/bin/clang -arch $arch" LDFLAGS="-arch $arch")
  fi
else
  syslibs="-ldl -pthread"
fi

echo "==> OpenSSL $openssl ($target)"
# no-autoload-config: the program must not read an openssl.cnf that belongs
# to another OpenSSL version on the user's machine.
(cd "$work/openssl"
  ./Configure "$target" no-shared no-module no-tests no-apps no-docs no-autoload-config \
    --prefix=/usr --libdir=lib --openssldir=/etc/ssl
  make -s -j"$jobs" build_libs) > "$work/openssl.log" 2>&1 || { tail -40 "$work/openssl.log"; exit 1; }
cp -R "$work/openssl/include/openssl" "$stage/include/"
find "$stage/include/openssl" -name '*.in' -delete
cp "$work/openssl/libssl.a" "$work/openssl/libcrypto.a" "$stage/lib/"

echo "==> ngtcp2 $ngtcp2 and Opus $opus"
(cd "$work/ngtcp2"
  ./configure ${autoconf_args[@]+"${autoconf_args[@]}"} --enable-lib-only --enable-static --disable-shared --with-openssl --prefix="$stage" \
    ${autoconf_env[@]+"${autoconf_env[@]}"} \
    PKG_CONFIG=true OPENSSL_CFLAGS="-I$stage/include" OPENSSL_LIBS="-L$stage/lib -lssl -lcrypto $syslibs"
  make -s -j"$jobs" && make -s install) > "$work/ngtcp2.log" 2>&1 &
ngtcp2_job=$!
(cd "$work/opus"
  ./configure ${autoconf_args[@]+"${autoconf_args[@]}"} --enable-static --disable-shared --disable-doc --disable-extra-programs --prefix="$stage" \
    ${autoconf_env[@]+"${autoconf_env[@]}"}
  make -s -j"$jobs" && make -s install) > "$work/opus.log" 2>&1 &
opus_job=$!
wait "$ngtcp2_job" || { tail -40 "$work/ngtcp2.log"; exit 1; }
wait "$opus_job" || { tail -40 "$work/opus.log"; exit 1; }
rm -rf "$stage/lib/pkgconfig" "$stage/share" "$stage"/lib/*.la

cp "$work/openssl/LICENSE.txt" "$stage/licenses/OpenSSL-$openssl.txt"
cp "$work/ngtcp2/COPYING" "$stage/licenses/ngtcp2-$ngtcp2.txt"
cp "$work/opus/COPYING" "$stage/licenses/Opus-$opus.txt"

if [[ "$os" == linux ]]; then
  echo "==> wgpu-native $wgpu"
  mkdir "$work/wgpu"
  unzip -q "$work/wgpu.zip" -d "$work/wgpu"
  cp -R "$work/wgpu/include/webgpu" "$stage/include/"
  cp "$work/wgpu/lib/libwgpu_native.a" "$stage/lib/"
else
  for lib in "$stage"/lib/*.a; do
    [[ -L "$lib" ]] && continue
    got=$(lipo -archs "$lib")
    [[ "$got" == "$arch" ]] || { echo "error: $lib has arch '$got', expected '$arch'" >&2; exit 1; }
  done
  # The Blood packages ask the linker for OpenSSL by Homebrew's versioned names.
  ln -s libssl.a "$stage/lib/libssl.4.a"
  ln -s libcrypto.a "$stage/lib/libcrypto.4.a"
fi
if compgen -G "$stage/lib/*.so*" >/dev/null || compgen -G "$stage/lib/*.dylib" >/dev/null; then
  echo "error: a shared library got into $stage/lib" >&2
  exit 1
fi
touch "$stage/.complete"
if ! mv "$stage" "$prefix" 2>/dev/null; then
  [[ -f "$prefix/.complete" ]] || { echo "error: could not create $prefix" >&2; exit 1; }
fi
echo "==> $prefix"
echo "$prefix" >&3
