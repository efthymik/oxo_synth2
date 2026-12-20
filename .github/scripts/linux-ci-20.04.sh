#!/usr/bin/env bash
# Build, strip, validate and test Linux_Cairo inside Ubuntu 20.04 (GCC 11 +
# CMake 3.25 from the InfeKt-FM1 CI setup). Produces
# dist/linux-ci/OxoSynth2-linux-x86_64-cairo.tar.gz.
set -euo pipefail

export DEBIAN_FRONTEND=noninteractive

apt-get update
apt-get install -y \
    ca-certificates wget git software-properties-common gnupg \
    build-essential ninja-build pkg-config

add-apt-repository -y universe
add-apt-repository -y ppa:ubuntu-toolchain-r/test

apt-get update
apt-get install -y \
    libxcb1-dev libxcb-keysyms1-dev libcairo2-dev \
    libfreetype6-dev libfontconfig1-dev zlib1g-dev zip \
    gcc-11 g++-11

cd /tmp
wget -q https://github.com/Kitware/CMake/releases/download/v3.25.0/cmake-3.25.0-linux-x86_64.tar.gz
tar zxf cmake-3.25.0-linux-x86_64.tar.gz
export PATH="/tmp/cmake-3.25.0-linux-x86_64/bin:$PATH"

cmake --version
gcc-11 --version | head -1
g++-11 --version | head -1

export CC=gcc-11
export CXX=g++-11

git config --global --add safe.directory /src
cd /src

echo "== build Linux_Cairo"
./build_linux_cairo.sh

bundle="Linux_Cairo/build/VST3/Release/OxoSynth2.vst3"
so="$bundle/Contents/x86_64-linux/OxoSynth2.so"
[[ -f "$so" ]] || { echo "missing deliverable: $so" >&2; exit 1; }

# Test the stripped deliverable, not the unstripped build product.
echo "== strip and audit"
strip --strip-unneeded "$so"
tools/check_deps.sh "$so"

glibc_max="$(objdump -T "$so" | grep -o -E 'GLIBC_[0-9.]+' | sed 's/GLIBC_//' | sort -V | tail -1)"
[[ -n "$glibc_max" ]] || { echo "no glibc version markers found in $so" >&2; exit 1; }
max_allowed="${OXO_MAX_GLIBC:-2.36}"
if [[ "$(printf '%s\n' "$glibc_max" "$max_allowed" | sort -V | tail -1)" != "$max_allowed" ]]; then
    echo "needs glibc $glibc_max, more than $max_allowed" >&2
    exit 1
fi
echo "needs glibc $glibc_max+ (ceiling $max_allowed)"

echo "== validator (stripped)"
home_dir="$(mktemp -d)"
trap 'rm -rf "$home_dir"' EXIT
if ! HOME="$home_dir" Linux_Cairo/build/bin/Release/validator "$bundle" > /tmp/validator-stripped.log 2>&1; then
    grep -aE '\[(Failed|Error)\]|Result:' /tmp/validator-stripped.log | head -40
    exit 1
fi
grep -a "Result:" /tmp/validator-stripped.log
rm -rf "$home_dir"
trap - EXIT

echo "== EngineCoreTests"
# -w: the Makefile's -Werror trips GCC-version-specific warnings that are not
# failures (same as tools/prepare_linux_installer).
make -s -C EngineCoreTests clean
make -s -C EngineCoreTests test CXX=g++-11 CXXFLAGS="-std=c++20 -O1 -w" | tail -1

echo "== package"
dist_root="dist/linux-ci"
stage="$dist_root/OxoSynth2-linux-x86_64-cairo"
rm -rf "$stage" "$dist_root/OxoSynth2-linux-x86_64-cairo.tar.gz"
mkdir -p "$stage"
cp -R "$bundle" "$stage/"
find "$stage" -type d -exec chmod 755 {} +
find "$stage" -type f -exec chmod 644 {} +
chmod 755 "$stage/OxoSynth2.vst3/Contents/x86_64-linux/OxoSynth2.so"
tar -czf "$dist_root/OxoSynth2-linux-x86_64-cairo.tar.gz" -C "$dist_root" "OxoSynth2-linux-x86_64-cairo"
echo "== packaged $dist_root/OxoSynth2-linux-x86_64-cairo.tar.gz"
