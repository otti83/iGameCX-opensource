#!/usr/bin/env bash
# Build everything here: scripts/build.sh [device|simulator]   (IGAMECX_JOBS: compilers at a time, default all but one core)
set -euo pipefail
cd "$(dirname "$0")/.."
lane=${1:-device}; case "$lane" in device|simulator) ;; *) sed -n 2p "$0" >&2; exit 64 ;; esac
export IGAMECX_JOBS=${IGAMECX_JOBS:-$(($(sysctl -n hw.ncpu) - 1))}
missing=0; for tool in cmake meson ninja python3 pkg-config; do command -v $tool >/dev/null || { echo "missing: $tool (brew install $tool)" >&2; missing=1; }; done
[ -x /opt/homebrew/opt/bison/bin/bison ] || [ -n "${IGAMECX_BISON:-}" ] || { echo "missing: bison 3 (brew install bison)" >&2; missing=1; }
[ -x .local/toolchains/llvm-mingw/bin/aarch64-w64-mingw32-clang ] && [ -d vendor/freetype/.git ] || { echo "run scripts/fetch.sh first" >&2; missing=1; }
[ $missing = 0 ] || exit 2
bash scripts/build-gnutls-ios.sh "$lane"
bash scripts/build-freetype-ios.sh "$lane"
bash scripts/build-ffmpeg.sh "$lane"
bash scripts/build-wine.sh tools
for part in "" -i386 -i386-font -i386-tls -audio; do bash scripts/build-wine.sh "$lane$part"; done
echo "built: vendor/wine/build-ios-$lane*, vendor/gnutls-deps/prefix-ios-$lane, vendor/ffmpeg-deps/prefix-$lane"
