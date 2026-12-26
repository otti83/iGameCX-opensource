#!/usr/bin/env bash
set -euo pipefail

ROOT=$(cd "$(dirname "$0")/.." && pwd)
DEPS="$ROOT/vendor/gnutls-deps"
LANE="${1:-all}"
IOS_MIN="${IGAMECX_IOS_VERSION_MIN:-18.0}"
JOBS="${IGAMECX_JOBS:-2}"

verify_archive() { echo "$2  $1" | shasum -a 256 -c - >/dev/null; }

build_one()
{
    local lane=$1 sdk_name triple expected src prefix sdk cc host=aarch64-apple-darwin
    case "$lane" in
        simulator) sdk_name=iphonesimulator; triple="arm64-apple-ios${IOS_MIN}-simulator"; expected=IOSSIMULATOR ;;
        device) sdk_name=iphoneos; triple="arm64-apple-ios${IOS_MIN}"; expected=IOS ;;
        macos) sdk_name=macosx; triple=arm64-apple-macos13.0; expected=MACOS ;;
        *) echo "unknown lane: $lane" >&2; exit 2 ;;
    esac
    src="$DEPS/src-$lane"; prefix="$DEPS/prefix-ios-$lane"
    [ "$lane" != macos ] || prefix="$DEPS/prefix-macos"
    sdk=$(xcrun --sdk "$sdk_name" --show-sdk-path); cc=$(xcrun --sdk "$sdk_name" --find clang)
    mkdir -p "$src" "$prefix"
    local stamp="$prefix/.igamecx-build-identity"
    local identity="lane=$lane ios_min=$IOS_MIN sdk=$(xcrun --sdk "$sdk_name" --show-sdk-version) xcode=$(xcodebuild -version | tr '\n' '/') cc=$($cc --version | head -1) gmp=6.3.0:a3c2b802 nettle=3.10.2:fe9ff51c gnutls=3.8.13:ffed8ec1 config=included-tasn1-unistring,no-p11,idn,compression,tpm,tools,tests,docs,asm"
    local started="$prefix/.igamecx-build-started"
    if [ -n "$(ls -A "$prefix" "$src" | grep -v ':$')" ] && [ "$(cat "$stamp" 2>/dev/null)" != "$identity" ] &&
       [ "$(cat "$started" 2>/dev/null)" != "$identity" ]; then
        echo "[build-gnutls-ios] made with another Xcode or unfinished, made again: $prefix"
        rm -rf "$prefix" "$src"; mkdir -p "$src" "$prefix"
    fi
    printf '%s\n' "$identity" >"$started"
    export CC="$cc -target $triple -isysroot $sdk"
    export CPPFLAGS="-I$prefix/include"
    export LDFLAGS="-L$prefix/lib"
    export PKG_CONFIG_PATH="$prefix/lib/pkgconfig"
    export PKG_CONFIG_LIBDIR="$prefix/lib/pkgconfig"

    local gmp="$DEPS/distfiles/gmp-6.3.0.tar.xz"
    local nettle="$DEPS/distfiles/nettle-3.10.2.tar.gz"
    local gnutls="$DEPS/distfiles/gnutls-3.8.13.tar.xz"
    verify_archive "$gmp" a3c2b80201b89e68616f4ad30bc66aee4927c3ce50e33929ca819d5c43538898
    verify_archive "$nettle" fe9ff51cb1f2abb5e65a6b8c10a92da0ab5ab6eaf26e7fc2b675c45f1fb519b5
    verify_archive "$gnutls" ffed8ec1bf09c2426d4f14aae377de4753b53e537d685e604e99a8b16ca9c97e

    if [ ! -f "$prefix/lib/libgmp.10.dylib" ]; then
        tar -xf "$gmp" -C "$src"
        (cd "$src/gmp-6.3.0" && ./configure --host="$host" --prefix="$prefix" \
            --disable-assembly --enable-shared --disable-static && make -j"$JOBS" && make install)
    fi
    if [ ! -f "$prefix/lib/libhogweed.6.dylib" ]; then
        tar -xf "$nettle" -C "$src"
        (cd "$src/nettle-3.10.2" && ./configure --host="$host" --prefix="$prefix" \
            --disable-assembler --disable-documentation --disable-static --enable-shared && \
            make -j"$JOBS" && make install)
    fi
    if [ ! -f "$prefix/lib/libgnutls.30.dylib" ]; then
        tar -xf "$gnutls" -C "$src"
        (cd "$src/gnutls-3.8.13" && ./configure --host="$host" --prefix="$prefix" \
            --with-included-libtasn1 --with-included-unistring --without-p11-kit --without-idn \
            --without-brotli --without-zstd --without-zlib --without-tpm --without-tpm2 \
            --disable-doc --disable-manpages --disable-tests --disable-tools --disable-cxx \
            --disable-nls --disable-libdane --disable-guile --disable-hardware-acceleration \
            --disable-static --enable-shared && make -j"$JOBS" && make install)
    fi

    local lib dep id leaf platform
    for lib in "$prefix"/lib/*.dylib; do
        [ -L "$lib" ] && continue
        id=$(otool -D "$lib" | tail -1); leaf=$(basename "$id")
        install_name_tool -id "@rpath/$leaf" "$lib"
        while IFS= read -r dep; do
            [ -n "$dep" ] && install_name_tool -change "$dep" "@rpath/$(basename "$dep")" "$lib"
        done < <(otool -L "$lib" | awk -v p="$prefix/lib/" 'NR>1 && index($1,p)==1 {print $1}')
    done
    for leaf in libgmp.10.dylib libnettle.8.dylib libhogweed.6.dylib libgnutls.30.dylib; do
        lib="$prefix/lib/$leaf"; [ -f "$lib" ] || { echo "missing $lib" >&2; exit 3; }
        platform=$(xcrun vtool -show-build "$lib" | awk '/platform/{print $2;exit}')
        [ "$platform" = "$expected" ] || { echo "$leaf platform=$platform expected=$expected" >&2; exit 4; }
        [ "$(otool -D "$lib" | tail -1)" = "@rpath/$leaf" ] || exit 5
        ! otool -L "$lib" | awk 'NR>1 {print}' | grep -Eq "$prefix|/opt/homebrew|/usr/local" || exit 6
    done
    printf '%s\n' "$identity" >"$stamp"
    echo "[build-gnutls-ios] PASS lane=$lane platform=$expected"
}

case "$LANE" in simulator|device|macos) build_one "$LANE" ;; all) build_one simulator; build_one device ;; *) exit 2 ;; esac
