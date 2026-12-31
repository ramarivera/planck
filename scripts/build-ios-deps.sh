#!/usr/bin/env bash
# Build the arm64 iOS 17 libraries for the Blood viewer with Xcode.
# Usage: scripts/build-ios-deps.sh [iphoneos|iphonesimulator|all]
# For each printed prefix, build Blood with these environment variables:
#   PLANCK_DEPS=$prefix BLOOD_CC=$PWD/scripts/blood-macos-cc.sh
# Link the viewer with -L$prefix/lib -lngtcp2_crypto_ossl -lngtcp2 -lssl -lcrypto -lopus.
# PLANCK_IOS_DEPS_ROOT overrides the install root. BLOOD_JOBS defaults to 4.
set -euo pipefail

usage() { echo "usage: $0 [iphoneos|iphonesimulator|all]" >&2; exit 2; }
(( $# <= 1 )) || usage
case "${1-all}" in
  all) platforms=(iphoneos iphonesimulator) ;;
  iphoneos|iphonesimulator) platforms=("$1") ;;
  -h|--help) sed -n '2,7s/^# //p' "$0"; exit 0 ;;
  *) usage ;;
esac
[[ $(uname -s) == Darwin ]] || { echo "error: iOS builds require Xcode on macOS" >&2; exit 1; }

# Match the desktop Blood release libraries.
openssl=4.1.1
openssl_sha=cb6a1080edd2f71fd0cf785d57df479fe67998aa166151f407cb50e50db8fc62
ngtcp2=1.26.0
ngtcp2_sha=85174d674e7f8fd911a827c6e483fd417b21b1f54d7853dac464cee446c8d35f
opus=1.6.1
opus_sha=6ffcb593207be92584df15b32466ed64bbec99109f007c82205f0194572411a1

root=${PLANCK_IOS_DEPS_ROOT:-"$HOME/.local/share/toolbox/planck/ios/deps"}
jobs=${BLOOD_JOBS:-4}
[[ $jobs =~ ^[1-9][0-9]*$ ]] || { echo "BLOOD_JOBS must be a positive integer" >&2; exit 2; }
mkdir -p "$root/src"
root=$(cd "$root" && pwd)
work=$(mktemp -d "$root/.build.XXXXXX")
cleanup() {
  local rc=$?
  if ((rc)); then
    for log in "$work"/*/*.log; do
      [[ ! -f $log ]] || tail -20 "$log" >&2
    done
  fi
  rm -rf -- "$work"
}
trap cleanup EXIT
exec 3>&1 1>&2

sha256() { shasum -a 256 "$1" | cut -d' ' -f1; }
recipe=$(sha256 "$0")
libraries=(ngtcp2_crypto_ossl ngtcp2 ssl crypto opus)
current() {
  local prefix=$1 name
  [[ -f "$prefix/.complete" && $(cat "$prefix/.complete") == "$recipe" ]] || return 1
  for name in "${libraries[@]}"; do
    [[ -s "$prefix/lib/lib$name.a" ]] || return 1
  done
  for name in ngtcp2/ngtcp2_crypto_ossl.h ngtcp2/ngtcp2.h openssl/ssl.h opus/opus.h; do
    [[ -s "$prefix/include/$name" ]] || return 1
  done
}

fetch() {
  local url=$1 hash=$2 file="$root/src/${1##*/}"
  if [[ -f $file && $(sha256 "$file") == "$hash" ]]; then return; fi
  echo "==> fetch $url"
  curl -fsSL --retry 3 "$url" -o "$work/download"
  [[ $(sha256 "$work/download") == "$hash" ]] || { echo "SHA-256 mismatch for $url"; exit 1; }
  mv "$work/download" "$file"
}

# Use a fresh source tree for each SDK. Both build arm64, so an architecture
# check alone cannot catch an object left over from the other platform.
build() (
  local sdk=$1 target=$2 triple=$3 stage="$work/$1/out"
  mkdir -p "$stage/include" "$stage/lib" "$stage/licenses"
  cd "$work/$sdk"
  for src in "openssl-$openssl" "ngtcp2-$ngtcp2" "opus-$opus"; do
    tar -xzf "$root/src/$src.tar.gz"
  done

  unset MACOSX_DEPLOYMENT_TARGET CPATH LIBRARY_PATH CPPFLAGS CXXFLAGS
  SDKROOT=$(xcrun --sdk "$sdk" --show-sdk-path)
  export SDKROOT IPHONEOS_DEPLOYMENT_TARGET=17.0
  export CC="xcrun --sdk $sdk clang" CXX="xcrun --sdk $sdk clang++"
  export CFLAGS="-target $triple -O2 -fPIC" LDFLAGS="-target $triple"
  export PKG_CONFIG_LIBDIR="$stage/lib/pkgconfig" PKG_CONFIG_PATH=""

  echo "==> OpenSSL $openssl ($sdk)"
  (
    cd "openssl-$openssl"
    ./Configure "$target" no-shared no-module no-tests no-apps no-docs no-autoload-config \
      --prefix=/usr --libdir=lib --openssldir=/etc/ssl
    make -s -j"$jobs" build_libs
    cp -R include/openssl "$stage/include/"
    find "$stage/include/openssl" -name '*.in' -delete
    cp libssl.a libcrypto.a "$stage/lib/"
    cp LICENSE.txt "$stage/licenses/OpenSSL-$openssl.txt"
  ) >openssl.log 2>&1

  # Explicitly cross-compile even on Apple silicon. Configure must never
  # run a device executable or discover the host's Homebrew libraries.
  common=(--build="$(uname -m)-apple-darwin" --host=aarch64-apple-darwin
          --enable-static --disable-shared --prefix="$stage")
  echo "==> ngtcp2 $ngtcp2 ($sdk)"
  (
    cd "ngtcp2-$ngtcp2"
    ./configure "${common[@]}" --enable-lib-only --with-openssl PKG_CONFIG=true \
      OPENSSL_CFLAGS="-I$stage/include" OPENSSL_LIBS="-L$stage/lib -lssl -lcrypto"
    make -s -j"$jobs"
    make -s install
    cp COPYING "$stage/licenses/ngtcp2-$ngtcp2.txt"
  ) >ngtcp2.log 2>&1
  echo "==> Opus $opus ($sdk)"
  (
    cd "opus-$opus"
    ./configure "${common[@]}" --disable-doc --disable-extra-programs
    make -s -j"$jobs"
    make -s install
    cp COPYING "$stage/licenses/Opus-$opus.txt"
  ) >opus.log 2>&1
  rm -rf "$stage/lib/pkgconfig" "$stage/share" "$stage"/lib/*.la

  # Force every object through the matching SDK linker before publishing.
  archives=()
  for name in "${libraries[@]}"; do
    archives+=("$stage/lib/lib$name.a")
  done
  echo 'int main(void) { return 0; }' >main.c
  xcrun --sdk "$sdk" clang -target "$triple" main.c -Wl,-all_load,-no_adhoc_codesign \
    "${archives[@]}" -o link-check
  echo "$recipe" >"$stage/.complete"
  mv "$stage" "$root/$sdk-${work##*.}"
  ln -s "$sdk-${work##*.}" "$work/current"
  mv -fh "$work/current" "$root/$sdk"
)

for sdk in "${platforms[@]}"; do
  prefix="$root/$sdk"
  if [[ -e "$prefix" && ! -L "$prefix" ]]; then
    echo "error: $prefix already exists and is not a symlink"
    exit 1
  fi
  if ! current "$prefix"; then
    fetch "https://github.com/openssl/openssl/releases/download/openssl-$openssl/openssl-$openssl.tar.gz" "$openssl_sha"
    fetch "https://github.com/ngtcp2/ngtcp2/releases/download/v$ngtcp2/ngtcp2-$ngtcp2.tar.gz" "$ngtcp2_sha"
    fetch "https://downloads.xiph.org/releases/opus/opus-$opus.tar.gz" "$opus_sha"
    case "$sdk" in
      iphoneos) build "$sdk" ios64-xcrun arm64-apple-ios17.0 ;;
      iphonesimulator) build "$sdk" iossimulator-arm64-xcrun arm64-apple-ios17.0-simulator ;;
    esac
  fi
  echo "$prefix" >&3
done
