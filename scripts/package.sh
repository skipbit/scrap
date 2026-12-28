#!/bin/bash
#
# Packs a built scrap binary into the archive a release attaches, with its
# checksum beside it.
#
#   scripts/package.sh <binary> <os>-<arch> <output-dir>
#
# The archive is scrap-<version>-<os>-<arch>.tar.gz and holds one directory of
# the same name with scrap, LICENSE, THIRD_PARTY_LICENSES and README.md. The
# last but one gathers the licenses of the libraries built into the binary, from
# the _deps directory of its build tree, and of the data in it, from licenses.
# The version is the git description without its leading v: 0.3.0 on a release
# tag, 0.3.0-2-g<hash> after it. The checksum file is in the format
# `sha256sum -c` reads.
#
# Fails when the binary does not report the version the tree describes, and
# checks the archive by unpacking it and asking the copy inside. Nothing is
# written to the output directory unless both checks pass.

set -euo pipefail

if [ "$#" -ne 3 ]; then
  echo "usage: $0 <binary> <os>-<arch> <output-dir>" >&2
  exit 2
fi

binary="$1"
platform="$2"
out="$3"
root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
work="$(mktemp -d)"
trap 'rm -rf "$work"' EXIT

cmake -D "SOURCE_DIR=$root" -D "NAME=scrap" -D "OUTPUT=$work/version" -P "$root/cmake/PrintVersion.cmake"
describe="$(sed -n 1p "$work/version")"
expected="$(sed -n 2p "$work/version")"

check_banner() {
  local banner
  banner="$("$1" --version)"
  if [ "$banner" != "$expected" ]; then
    echo "error: $1 reports '$banner', expected '$expected'" >&2
    exit 1
  fi
}

check_banner "$binary"

deps="$(dirname "$binary")/../_deps"

# Each line names a library, or data, and its license file. The libcurl and zlib
# of macOS come with the system, and Mbed TLS only serves the libcurl built in
# on Linux.
third_party_licenses() {
  echo "CLI11 $deps/cli11-src/LICENSE"
  echo "toml++ $deps/tomlplusplus-src/LICENSE"
  echo "liblzma $deps/xz-src/COPYING.0BSD"
  echo "Unicode-data $root/licenses/Unicode.txt"
  case "$platform" in
    linux-*)
      echo "libcurl $deps/curl-src/COPYING"
      echo "Mbed-TLS $deps/mbedtls-src/LICENSE"
      echo "TF-PSA-Crypto $deps/mbedtls-src/tf-psa-crypto/LICENSE"
      echo "zlib $deps/zlib-src/LICENSE"
      ;;
  esac
}

write_third_party_licenses() {
  local library file
  while read -r library file; do
    if [ ! -f "$file" ]; then
      echo "error: no license file for $library at $file" >&2
      exit 1
    fi
    printf '%s\n\n' "=== $library ==="
    cat "$file"
    printf '\n'
  done < <(third_party_licenses)
}

name="scrap-${describe#v}-$platform"
mkdir -p "$work/$name" "$work/dist" "$work/unpacked"
cp "$binary" "$work/$name/scrap"
cp "$root/LICENSE" "$root/README.md" "$work/$name/"
write_third_party_licenses > "$work/$name/THIRD_PARTY_LICENSES"
tar -C "$work" -czf "$work/dist/$name.tar.gz" "$name"
(cd "$work/dist" && cmake -E sha256sum "$name.tar.gz" > "$name.tar.gz.sha256")

tar -C "$work/unpacked" -xzf "$work/dist/$name.tar.gz"
check_banner "$work/unpacked/$name/scrap"
while read -r library _; do
  if ! grep -qxF "=== $library ===" "$work/unpacked/$name/THIRD_PARTY_LICENSES"; then
    echo "error: the archive holds no license for $library" >&2
    exit 1
  fi
done < <(third_party_licenses)

mkdir -p "$out"
mv "$work/dist/$name.tar.gz" "$work/dist/$name.tar.gz.sha256" "$out/"
echo "$out/$name.tar.gz"
