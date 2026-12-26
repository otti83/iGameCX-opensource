#!/usr/bin/env bash
set -euo pipefail

ROOT=$(cd "$(dirname "$0")/.." && pwd)
SOURCE="${IGAMECX_FREETYPE_SOURCE:-$ROOT/vendor/freetype}"
LANE="${1:-all}"
IOS_MIN="${IGAMECX_IOS_VERSION_MIN:-18.0}"
JOBS="${IGAMECX_JOBS:-2}"
PIN=42608f77f20749dd6ddc9e0536788eaad70ea4b5

[ "$(git -C "$SOURCE" rev-parse HEAD)" = "$PIN" ] || {
    echo "[build-freetype-ios] unexpected source revision" >&2; exit 2;
}

build_one()
{
    local lane=$1 sdk_name triple expected build sdk system_name=iOS
    case "$lane" in
        simulator) sdk_name=iphonesimulator; triple="arm64-apple-ios${IOS_MIN}-simulator"; expected=IOSSIMULATOR ;;
        device) sdk_name=iphoneos; triple="arm64-apple-ios${IOS_MIN}"; expected=IOS ;;
        macos) sdk_name=macosx; triple=arm64-apple-macos13.0; expected=MACOS; system_name=Darwin ;;
        *) echo "unknown lane: $lane" >&2; exit 2 ;;
    esac
    build="$SOURCE/build-ios-$lane"
    [ "$lane" != macos ] || build="$SOURCE/build-macos"
    sdk=$(xcrun --sdk "$sdk_name" --show-sdk-path)
    . "$ROOT/scripts/sdk-changed.sh"; discard_if_sdk_changed "$build" "$sdk"
    local fresh=()
    if [ -f "$build/CMakeCache.txt" ] &&
       ! grep -Fxq "CMAKE_HOME_DIRECTORY:INTERNAL=$SOURCE" "$build/CMakeCache.txt"; then fresh=(--fresh); fi
    cmake ${fresh[@]+"${fresh[@]}"} -S "$SOURCE" -B "$build" \
        -DCMAKE_SYSTEM_NAME="$system_name" -DCMAKE_OSX_SYSROOT="$sdk" \
        -DCMAKE_OSX_ARCHITECTURES=arm64 \
        -DCMAKE_C_FLAGS="-target $triple -isysroot $sdk -arch arm64 -Dsetjmp=_setjmp -Dlongjmp=_longjmp" \
        -DCMAKE_BUILD_TYPE=Release -DBUILD_SHARED_LIBS=ON \
        -DFT_DISABLE_HARFBUZZ=ON -DFT_DISABLE_BROTLI=ON \
        -DFT_DISABLE_BZIP2=ON -DFT_DISABLE_PNG=ON -DFT_DISABLE_ZLIB=ON
    cmake --build "$build" --parallel "$JOBS"
    local output="$build/libfreetype.6.dylib"
    [ -f "$output" ] || { echo "missing $output" >&2; exit 3; }
    install_name_tool -id @rpath/libfreetype.6.dylib "$output"
    local platform
    platform=$(xcrun vtool -show-build "$output" | awk '/platform/{print $2;exit}')
    [ "$platform" = "$expected" ] || { echo "platform=$platform expected=$expected" >&2; exit 4; }
    echo "[build-freetype-ios] PASS lane=$lane platform=$platform source=$PIN output=$output"
}

case "$LANE" in
    simulator|device|macos) build_one "$LANE" ;;
    all) build_one simulator; build_one device ;;
    *) echo "usage: $0 [simulator|device|macos|all]" >&2; exit 2 ;;
esac
