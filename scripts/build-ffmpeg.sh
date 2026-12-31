#!/usr/bin/env bash
set -euo pipefail

ROOT=$(cd "$(dirname "$0")/.." && pwd)
OUT="${IGAMECX_FFMPEG_OUT:-$ROOT/vendor/ffmpeg-deps}"
LANE="${1:-all}"
IOS_MIN="${IGAMECX_IOS_VERSION_MIN:-18.0}"
JOBS="${IGAMECX_JOBS:-2}"
VERSION=8.1.1
SHA256=b6863adde98898f42602017462871b5f6333e65aec803fdd7a6308639c52edf3   # signed by ffmpeg-devel (FCF986EA15E6E293A5644F10B4322F04D67658D8)
TARBALL="ffmpeg-$VERSION.tar.xz"
DAV1D_VERSION=1.5.4
DAV1D_SHA256=686616b7c69eb88d44459391ab25cac13b6647a3b288835c5784e71c1514a5c5   # videolan's .sha256
DAV1D_TARBALL="dav1d-$DAV1D_VERSION.tar.xz"

DECODERS=h264,hevc,aac_at,mp1,mp2,mp3,ac3,flac,alac,vorbis,opus
DECODERS+=,wmav1,wmav2,wmapro,wmalossless,wmavoice,wmv1,wmv2,wmv3,vc1,wmv3image,vc1image,mss1,mss2,msmpeg4v1,msmpeg4v2,msmpeg4v3
DECODERS+=,mpeg1video,mpeg2video,mpegvideo,mpeg4,h263,flv,vp3,theora,vp5,vp6,vp6a,vp6f,vp8,vp9
DECODERS+=,indeo2,indeo3,indeo4,indeo5,cinepak,mjpeg,msvideo1,msrle,rawvideo,qtrle,rpza,tscc,tscc2,dvvideo,zmbv,huffyuv,ffvhuff,png
DECODERS+=,libdav1d
DECODERS+=,pcm_u8,pcm_s16le,pcm_s16be,pcm_s24le,pcm_s32le,pcm_f32le,pcm_f64le,pcm_alaw,pcm_mulaw
DECODERS+=,adpcm_ms,adpcm_ima_wav,adpcm_ima_qt,adpcm_yamaha,adpcm_swf,gsm_ms,truespeech,sipr,cook,atrac3,nellymoser
DEMUXERS=asf,avi,mpegps,mpegts,mpegvideo,m4v,mov,matroska,ogg,wav,mp3,aac,ac3,flac,flv,aiff,h264,hevc,vc1,ivf
PARSERS=av1,h264,hevc,mpegvideo,mpeg4video,mpegaudio,vc1,aac,ac3,vp3,vp8,vp9,vorbis,opus,flac,mjpeg,h263
BSFS=h264_mp4toannexb,hevc_mp4toannexb,aac_adtstoasc,vp9_superframe_split,mpeg4_unpack_bframes
HWACCELS=h264_videotoolbox,hevc_videotoolbox

die() { echo "[build-ffmpeg] ERROR: $*" >&2; exit 2; }
fetch() {
    mkdir -p "$OUT"
    [ -f "$OUT/$TARBALL" ] || curl -fsSL "https://ffmpeg.org/releases/$TARBALL" -o "$OUT/$TARBALL"
    echo "$SHA256  $OUT/$TARBALL" | shasum -a 256 -c - >/dev/null || die "wrong hash: $OUT/$TARBALL"
    if [ ! -f "$OUT/src/ffmpeg-$VERSION/configure" ]; then
        rm -rf "$OUT/src"; mkdir -p "$OUT/src"; tar -xf "$OUT/$TARBALL" -C "$OUT/src"
    fi
    [ -f "$OUT/$DAV1D_TARBALL" ] || curl -fsSL "https://downloads.videolan.org/pub/videolan/dav1d/$DAV1D_VERSION/$DAV1D_TARBALL" -o "$OUT/$DAV1D_TARBALL"
    echo "$DAV1D_SHA256  $OUT/$DAV1D_TARBALL" | shasum -a 256 -c - >/dev/null || die "wrong hash: $OUT/$DAV1D_TARBALL"
    if [ ! -f "$OUT/src/dav1d-$DAV1D_VERSION/meson.build" ]; then
        mkdir -p "$OUT/src"; tar -xf "$OUT/$DAV1D_TARBALL" -C "$OUT/src"
    fi
}

build_dav1d() {
    local lane=$1 dav=$2 sdk=$3 cc=$4 triple=$5 system=darwin
    rm -rf "$dav"; mkdir -p "$dav"
    cat > "$dav/cross.ini" <<CROSS
[binaries]
c = ['$cc', '-target', '$triple', '-isysroot', '$sdk']
ar = 'ar'
strip = 'strip'
[built-in options]
c_args = ['-ffile-prefix-map=$OUT=ffmpeg']
[host_machine]
system = '$system'
cpu_family = 'aarch64'
cpu = 'arm64'
endian = 'little'
CROSS
    meson setup "$dav/build" "$OUT/src/dav1d-$DAV1D_VERSION" --cross-file "$dav/cross.ini" --prefix="$dav" --libdir=lib \
        --buildtype=release --default-library=static -Db_ndebug=true -Denable_tools=false -Denable_tests=false > "$dav/meson.log" \
        || die "dav1d setup failed: $lane"
    ninja -C "$dav/build" -j"$JOBS" install > "$dav/make.log" 2>&1 || { tail -30 "$dav/make.log" >&2; die "dav1d build failed: $lane"; }
}

build_one() {
    local lane=$1 sdk_name triple
    case "$lane" in
        simulator) sdk_name=iphonesimulator; triple="arm64-apple-ios${IOS_MIN}-simulator" ;;
        device) sdk_name=iphoneos; triple="arm64-apple-ios${IOS_MIN}" ;;
        macos) sdk_name=macosx; triple=arm64-apple-macos13.0 ;;
        *) die "unknown lane: $lane" ;;
    esac
    local prefix="$OUT/prefix-$lane" build="$OUT/build-$lane" sdk cc
    sdk=$(xcrun --sdk "$sdk_name" --show-sdk-path); cc=$(xcrun --sdk "$sdk_name" --find clang)
    local identity
    identity="version=$VERSION sdk=$(xcrun --sdk "$sdk_name" --show-sdk-version) ios_min=$IOS_MIN script=$(shasum -a 256 "$ROOT/scripts/build-ffmpeg.sh" | cut -c1-16)"
    [ "$(cat "$prefix/.igamecx-build-identity" 2>/dev/null)" != "$identity" ] || { echo "[build-ffmpeg] up to date: $lane"; return 0; }
    rm -rf "$prefix" "$build"; mkdir -p "$prefix" "$build"
    local dav="$OUT/dav1d-$lane"
    build_dav1d "$lane" "$dav" "$sdk" "$cc" "$triple"
    (cd "$build" && PKG_CONFIG_LIBDIR="$dav/lib/pkgconfig" "$OUT/src/ffmpeg-$VERSION/configure" --prefix="$prefix" \
        --enable-cross-compile --target-os=darwin --arch=aarch64 --cc="$cc" --sysroot="$sdk" \
        --extra-cflags="-target $triple -ffile-prefix-map=$OUT=ffmpeg" --extra-ldflags="-target $triple -Wl,-headerpad_max_install_names" \
        --install-name-dir=@rpath --enable-shared --disable-static --enable-pic --disable-debug \
        --disable-autodetect --disable-programs --disable-doc --disable-network --disable-avdevice --disable-avfilter \
        --disable-everything --enable-libdav1d --pkg-config=pkg-config --pkg-config-flags=--static --enable-videotoolbox --enable-audiotoolbox --enable-pthreads \
        --enable-decoder="$DECODERS" --enable-demuxer="$DEMUXERS" --enable-parser="$PARSERS" \
        --enable-bsf="$BSFS" --enable-hwaccel="$HWACCELS" > configure.log)
    grep -q '^License: LGPL version 2.1 or later' "$build/configure.log" || die "not an LGPL 2.1 configuration"
    ! grep -Eq '^#define CONFIG_(GPL|NONFREE|VERSION3) 1' "$build/config.h" || die "GPL/nonfree/v3 configuration"
    make -C "$build" -j"$JOBS" > "$build/make.log" 2>&1 || { tail -30 "$build/make.log" >&2; die "make failed: $lane"; }
    make -C "$build" install >> "$build/make.log" 2>&1 || die "install failed: $lane"
    local lib
    for lib in "$prefix"/lib/*.dylib; do
        [ -L "$lib" ] && continue
        xcrun strip -x "$lib"; codesign --force --sign - "$lib"
    done
    printf '%s\n' "$identity" > "$prefix/.igamecx-build-identity"
    echo "[build-ffmpeg] PASS $lane -> $prefix"
}

fetch
case "$LANE" in
    all) build_one macos; build_one simulator; build_one device ;;
    *) build_one "$LANE" ;;
esac
