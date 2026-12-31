#!/usr/bin/env bash
set -euo pipefail

ROOT=$(cd "$(dirname "$0")/.." && pwd)
WINE="${IGAMECX_WINE_SOURCE:-$ROOT/vendor/wine}"
LANE="${1:-all}"
. "$ROOT/scripts/wine-dll-list.sh"
IOS_MIN="${IGAMECX_IOS_VERSION_MIN:-18.0}"
JOBS="${IGAMECX_JOBS:-2}"
LLVM_MINGW="${IGAMECX_LLVM_MINGW:-$ROOT/.local/toolchains/llvm-mingw}"
TOOLS="${IGAMECX_WINE_TOOLS:-$WINE/build-macos-tools}"
if [ -n "${IGAMECX_BISON:-}" ]; then
    export BISON="$IGAMECX_BISON"
elif [ -x /opt/homebrew/opt/bison/bin/bison ]; then
    export BISON=/opt/homebrew/opt/bison/bin/bison
else
    export BISON="$(command -v bison)"
fi
"$BISON" --version | head -1

. "$ROOT/scripts/sdk-changed.sh"
die() { echo "[build-wine] ERROR: $*" >&2; exit 2; }
[ -f "$WINE/configure" ] || die "Wine source missing: $WINE"
command -v xcrun >/dev/null || die "xcrun not found"

renew_sdk() { # renew_sdk BUILD SDK
    sdk_changed "$1" "$2" || return 0
    echo "[build-wine] configured with another SDK; the native side is made again: $1"
    find "$1" -type f \( -name '*.o' -o -name '*.so' -o -name '*.dylib' -o -name '*.a' \) -not -path '*-windows/*' -delete
    rm -f "$1/config.status" "$1/config.cache" "$1/Makefile"
}

build_tools() {
    local sdk cc build
    sdk=$(xcrun --sdk macosx --show-sdk-path)
    cc=$(xcrun --sdk macosx --find clang)
    build="$TOOLS"; renew_sdk "$build" "$sdk"
    [ -x "$LLVM_MINGW/bin/aarch64-w64-mingw32-clang" ] || die "llvm-mingw missing: $LLVM_MINGW"
    mkdir -p "$build"
    if [ ! -f "$build/Makefile" ] || [ "${IGAMECX_WINE_RECONFIGURE:-0}" = 1 ] ||
       ! grep -Fxq "srcdir = $WINE" "$build/Makefile"; then
        (cd "$build" && PATH="$LLVM_MINGW/bin:$PATH" "$WINE/configure" \
            --enable-archs=aarch64 --without-x --without-vulkan \
            --without-freetype --without-gnutls --without-cups --without-dbus \
            --without-gstreamer --without-pulse --without-alsa --without-sdl \
            --without-usb --without-v4l2 --without-wayland --without-fontconfig \
            --without-mingw --disable-tests CC="$cc" \
            CFLAGS="-isysroot $sdk -mmacosx-version-min=13.0" \
            LDFLAGS="-isysroot $sdk -mmacosx-version-min=13.0" \
            2>&1 | tee configure.log)
    fi
    PATH="$LLVM_MINGW/bin:$PATH" make -C "$build" -j"$JOBS" \
        tools/makedep tools/winebuild/winebuild tools/winegcc/winegcc \
        tools/widl/widl tools/wmc/wmc tools/wrc/wrc tools/make_xftmpl nls/locale.nls \
        2>&1 | tee "$build/make-tools.log"
    [ -x "$build/tools/winegcc/winegcc" ] || die "host winegcc missing"
}

check_lane_flags() {
    grep -q '^CFLAGS .*-include .*igx_slot_env.h' "$1/Makefile" && grep -q '^x86_64_CFLAGS = .*-ffile-prefix-map' "$1/Makefile" ||
        die "$1/Makefile lost its flags (regenerated during the build, a Makefile.in changed?): delete the objects this run built and run again"
    grep -q '^CFLAGS .*-O2 ' "$1/Makefile" || die "$1/Makefile lost -O2 (regenerated during the build?): delete the objects this run built and run again"
    local ruleless; ruleless=$(grep -a "Nothing to be done for" "$1/make.log" | head -5 || true)
    [ -z "$ruleless" ] || die "$1 has files that no rule makes (see their Makefile.in, ENABLE_ARCHS): $ruleless"
}

build_lane() {
    local lane="$1" sdk_name triple min_flag expected build sdk cc cxx audio=0 i386=0 font=0 tls=0 coreaudio_arg=--without-coreaudio archs=aarch64,x86_64
    local freetype_arg=--without-freetype freetype_cflags= freetype_libs= freetype_soname=
    local gnutls_arg=--without-gnutls gnutls_cflags= gnutls_libs= gnutls_soname=
    local ffmpeg_args=() ffmpeg_prefix=
    local native_defines= framework_overrides=(APPLICATIONSERVICES_LIBS= DISKARBITRATION_LIBS= APPKIT_LIBS= SECURITY_LIBS= IOKIT_LIBS= ac_cv_header_IOKit_IOKitLib_h=no)
    case "$lane" in
        macos|macos-audio|macos-i386)
            sdk_name=macosx; triple=arm64-apple-macos13.0
            min_flag=-mmacosx-version-min=13.0; expected=MACOS
            build="$WINE/build-macos-runtime"
            if [ "$lane" = macos-audio ]; then
                audio=1; coreaudio_arg=--with-coreaudio; build="$WINE/build-macos-audio"
            fi
            if [ "$lane" = macos-i386 ]; then
                i386=1; archs=i386,aarch64,x86_64
                build="$WINE/build-macos-i386"
                gnutls_arg=--with-gnutls
                gnutls_prefix="$ROOT/vendor/gnutls-deps/prefix-macos"
                gnutls_cflags="-I$gnutls_prefix/include"
                gnutls_libs="-L$gnutls_prefix/lib -lgnutls"
                gnutls_soname=@rpath/libgnutls.30.dylib
                [ -f "$gnutls_prefix/lib/libgnutls.30.dylib" ] ||
                    die "build macOS GnuTLS first: bash scripts/build-gnutls-ios.sh macos"
            fi
            native_defines=-DIGAMECX_MACOS_NATIVE=1
            framework_overrides=()
            freetype_arg=--with-freetype
            freetype_cflags="-I$ROOT/vendor/freetype/include"
            freetype_libs="-L$ROOT/vendor/freetype/build-macos -lfreetype"
            freetype_soname=@rpath/libfreetype.6.dylib
            [ -f "$ROOT/vendor/freetype/build-macos/libfreetype.6.dylib" ] || die "build macOS FreeType first"
            ;;
        simulator)
            sdk_name=iphonesimulator
            triple="arm64-apple-ios${IOS_MIN}-simulator"
            min_flag="-mios-simulator-version-min=${IOS_MIN}"
            expected=IOSSIMULATOR
            build="${IGAMECX_WINE_SIM_BUILD:-$WINE/build-ios-simulator}"
            ;;
        device)
            sdk_name=iphoneos
            triple="arm64-apple-ios${IOS_MIN}"
            min_flag="-mios-version-min=${IOS_MIN}"
            expected=IOS
            build="${IGAMECX_WINE_DEVICE_BUILD:-$WINE/build-ios-device}"
            ;;
        simulator-audio)
            audio=1; coreaudio_arg=--with-coreaudio
            sdk_name=iphonesimulator
            triple="arm64-apple-ios${IOS_MIN}-simulator"
            min_flag="-mios-simulator-version-min=${IOS_MIN}"
            expected=IOSSIMULATOR
            build="${IGAMECX_WINE_SIM_AUDIO_BUILD:-$WINE/build-ios-simulator-audio}"
            ;;
        device-audio)
            audio=1; coreaudio_arg=--with-coreaudio
            sdk_name=iphoneos
            triple="arm64-apple-ios${IOS_MIN}"
            min_flag="-mios-version-min=${IOS_MIN}"
            expected=IOS
            build="${IGAMECX_WINE_DEVICE_AUDIO_BUILD:-$WINE/build-ios-device-audio}"
            ;;
        simulator-i386)
            i386=1; archs=i386,aarch64,x86_64
            sdk_name=iphonesimulator
            triple="arm64-apple-ios${IOS_MIN}-simulator"
            min_flag="-mios-simulator-version-min=${IOS_MIN}"
            expected=IOSSIMULATOR
            build="${IGAMECX_WINE_SIM_I386_BUILD:-$WINE/build-ios-simulator-i386}"
            ;;
        device-i386)
            i386=1; archs=i386,aarch64,x86_64
            sdk_name=iphoneos
            triple="arm64-apple-ios${IOS_MIN}"
            min_flag="-mios-version-min=${IOS_MIN}"
            expected=IOS
            build="${IGAMECX_WINE_DEVICE_I386_BUILD:-$WINE/build-ios-device-i386}"
            ;;
        simulator-i386-font)
            i386=1; font=1; archs=i386,aarch64,x86_64; freetype_arg=--with-freetype
            sdk_name=iphonesimulator
            triple="arm64-apple-ios${IOS_MIN}-simulator"
            min_flag="-mios-simulator-version-min=${IOS_MIN}"
            expected=IOSSIMULATOR
            build="${IGAMECX_WINE_SIM_I386_FONT_BUILD:-$WINE/build-ios-simulator-i386-font}"
            freetype_cflags="-I$ROOT/vendor/freetype/include"
            freetype_libs="-L$ROOT/vendor/freetype/build-ios-simulator -lfreetype"
            freetype_soname="@rpath/libfreetype.6.dylib"
            ;;
        device-i386-font)
            i386=1; font=1; archs=i386,aarch64,x86_64; freetype_arg=--with-freetype
            sdk_name=iphoneos
            triple="arm64-apple-ios${IOS_MIN}"
            min_flag="-mios-version-min=${IOS_MIN}"
            expected=IOS
            build="${IGAMECX_WINE_DEVICE_I386_FONT_BUILD:-$WINE/build-ios-device-i386-font}"
            freetype_cflags="-I$ROOT/vendor/freetype/include"
            freetype_libs="-L$ROOT/vendor/freetype/build-ios-device -lfreetype"
            freetype_soname="@rpath/libfreetype.6.dylib"
            ;;
        simulator-i386-tls)
            i386=1; tls=1; archs=i386,aarch64,x86_64; gnutls_arg=--with-gnutls
            sdk_name=iphonesimulator; triple="arm64-apple-ios${IOS_MIN}-simulator"
            min_flag="-mios-simulator-version-min=${IOS_MIN}"; expected=IOSSIMULATOR
            build="${IGAMECX_WINE_SIM_I386_TLS_BUILD:-$WINE/build-ios-simulator-i386-tls}"
            gnutls_cflags="-I$ROOT/vendor/gnutls-deps/prefix-ios-simulator/include"
            gnutls_libs="-L$ROOT/vendor/gnutls-deps/prefix-ios-simulator/lib -lgnutls"
            gnutls_soname="@rpath/libgnutls.30.dylib" ;;
        device-i386-tls)
            i386=1; tls=1; archs=i386,aarch64,x86_64; gnutls_arg=--with-gnutls
            sdk_name=iphoneos; triple="arm64-apple-ios${IOS_MIN}"
            min_flag="-mios-version-min=${IOS_MIN}"; expected=IOS
            build="${IGAMECX_WINE_DEVICE_I386_TLS_BUILD:-$WINE/build-ios-device-i386-tls}"
            gnutls_cflags="-I$ROOT/vendor/gnutls-deps/prefix-ios-device/include"
            gnutls_libs="-L$ROOT/vendor/gnutls-deps/prefix-ios-device/lib -lgnutls"
            gnutls_soname="@rpath/libgnutls.30.dylib" ;;
        *) die "unknown lane: $lane" ;;
    esac
    case "$lane" in
        macos|macos-i386) ffmpeg_prefix=macos ;;
        simulator|simulator-i386) ffmpeg_prefix=simulator ;;
        device|device-i386) ffmpeg_prefix=device ;;
    esac
    if [ -n "$ffmpeg_prefix" ]; then
        ffmpeg_prefix="${IGAMECX_FFMPEG_OUT:-$ROOT/vendor/ffmpeg-deps}/prefix-$ffmpeg_prefix"
        [ -f "$ffmpeg_prefix/lib/libavcodec.dylib" ] || die "build FFmpeg first: bash scripts/build-ffmpeg.sh (missing $ffmpeg_prefix)"
        ffmpeg_args=(--enable-winegstreamer FFMPEG_CFLAGS="-I$ffmpeg_prefix/include"
            FFMPEG_LIBS="-L$ffmpeg_prefix/lib -lavformat -lavcodec -lswscale -lswresample -lavutil")
    fi
    [ -x "$LLVM_MINGW/bin/aarch64-w64-mingw32-clang" ] || die "llvm-mingw missing: $LLVM_MINGW"
    [ -x "$LLVM_MINGW/bin/x86_64-w64-mingw32-clang" ] || die "x86_64 llvm-mingw missing: $LLVM_MINGW"
    [ -x "$TOOLS/tools/winegcc/winegcc" ] || die "host tools missing: run '$0 tools'"
    sdk=$(xcrun --sdk "$sdk_name" --show-sdk-path)
    cc=$(xcrun --sdk "$sdk_name" --find clang)
    cxx=$(xcrun --sdk "$sdk_name" --find clang++)
    mkdir -p "$build"; renew_sdk "$build" "$sdk"
    local config_build=()
    if [ "$expected" != MACOS ]; then
        config_build=("--build=$("$WINE/tools/config.guess")")
    fi
    if [ ! -f "$build/Makefile" ] || [ "${IGAMECX_WINE_RECONFIGURE:-0}" = 1 ] ||
       ! grep -Fxq "srcdir = $WINE" "$build/Makefile" ||
       { [ -n "$ffmpeg_prefix" ] && ! grep -q "^FFMPEG_CFLAGS = -I$ffmpeg_prefix/include" "$build/Makefile"; } ||
       { [ "$expected" != MACOS ] && [ "$WINE/configure" -nt "$build/config.status" ]; }; then
        (cd "$build" && PATH="$LLVM_MINGW/bin:$PATH" "$WINE/configure" \
            ${config_build[@]+"${config_build[@]}"} --host=aarch64-apple-darwin --with-wine-tools="$TOOLS" \
            --enable-archs="$archs" --enable-wow64cpu=aarch64,x86_64 \
            --enable-services=aarch64,x86_64 --enable-rpcss=aarch64,x86_64 --enable-plugplay=aarch64,x86_64 \
            --without-x --without-vulkan "$freetype_arg" "$gnutls_arg" \
            --without-cups --without-dbus --without-gstreamer --without-pulse \
            --without-alsa --without-sdl --without-usb --without-v4l2 \
            --without-wayland --without-fontconfig --without-mingw \
            --without-pcsclite --disable-icu "$coreaudio_arg" \
            --disable-winemac.drv --disable-tests \
            CC="$cc" CXX="$cxx" \
            CFLAGS="-target $triple -isysroot $sdk -arch arm64 $min_flag -D__IGAMECX_TEB_VIA_TPIDR $native_defines" \
            LDFLAGS="-target $triple -isysroot $sdk -arch arm64 $min_flag -Wl,-headerpad_max_install_names" \
            FREETYPE_CFLAGS="$freetype_cflags" FREETYPE_LIBS="$freetype_libs" \
            ac_cv_lib_soname_freetype="$freetype_soname" \
            GNUTLS_CFLAGS="$gnutls_cflags" GNUTLS_LIBS="$gnutls_libs" \
            ac_cv_lib_soname_gnutls="$gnutls_soname" \
            ${ffmpeg_args[@]+"${ffmpeg_args[@]}"} \
            ${framework_overrides[@]+"${framework_overrides[@]}"} \
            2>&1 | tee configure.log)
    fi
    if grep -q '^x86_64_CFLAGS = .*-ffile-prefix-map' "$build/Makefile"; then : > "$build/.igx-stamp-prefix-map"; fi
    PATH="$LLVM_MINGW/bin:$PATH" make -C "$build" Makefile
    if [ "$expected" != MACOS ]; then
    sed -i.igx-bak \
        -e 's/ -framework AppKit//g' \
        -e 's/ -framework DiskArbitration//g' \
        -e 's/ -framework ApplicationServices//g' \
        -e 's/ -framework CoreServices//g' \
        -e 's/ -framework AudioUnit//g' \
        -e 's/ -framework PCSC//g' \
        -e 's/ -framework IOKit//g' "$build/Makefile"
    rm -f "$build/Makefile.igx-bak"
    fi
    if ! grep -q '^aarch64_CFLAGS = .*__IGAMECX_TEB_VIA_TPIDR' "$build/Makefile"; then
        sed -i.igx-bak \
            -e 's/^aarch64_CFLAGS = /aarch64_CFLAGS = -D__IGAMECX_TEB_VIA_TPIDR /' \
            -e 's/^x86_64_CFLAGS = /x86_64_CFLAGS = -D__IGAMECX_TEB_VIA_TPIDR /' \
            -e '/^EXTRACFLAGS *=/s/$/ -D__IGAMECX_TEB_VIA_TPIDR/' "$build/Makefile"
        rm -f "$build/Makefile.igx-bak"
    fi
    if ! grep -q '^x86_64_CFLAGS = .*-ffile-prefix-map' "$build/Makefile"; then
        sed -i.igx-bak \
            -e "s|^x86_64_CFLAGS = |x86_64_CFLAGS = -ffile-prefix-map=$WINE=wine -ffile-prefix-map=$build=build |" \
            -e "s|^i386_CFLAGS = \(..*\)|i386_CFLAGS = -ffile-prefix-map=$WINE=wine -ffile-prefix-map=$build=build \1|" \
            -e "s|^x86_64_LDFLAGS = \(.*\)|x86_64_LDFLAGS = \1 -Wl,-Brepro|" \
            -e "s|^i386_LDFLAGS = \(..*\)|i386_LDFLAGS = \1 -Wl,-Brepro|" "$build/Makefile"
        rm -f "$build/Makefile.igx-bak"
        if [ ! -f "$build/.igx-stamp-prefix-map" ]; then
            find "$build" \( -path '*/x86_64-windows/*' -o -path '*/i386-windows/*' \) \( -name '*.o' -o -name '*.dll' -o -name '*.exe' -o -name '*.sys' -o -name '*.drv' -o -name '*.a' \) -delete
            : > "$build/.igx-stamp-prefix-map"
        fi
    fi
    if ! grep -q '^CFLAGS .*-include .*igx_slot_env.h' "$build/Makefile"; then
        sed -i.igx-bak -e "/^CFLAGS *=/s|\$| -include $WINE/include/wine/igx_slot_env.h|" "$build/Makefile"
        rm -f "$build/Makefile.igx-bak"
    fi
    if ! grep -q '^CFLAGS .*-O2 ' "$build/Makefile"; then
        sed -i.igx-bak -e "/^CFLAGS *=/s|= |= -O2 |" "$build/Makefile"
        rm -f "$build/Makefile.igx-bak"
    fi
    grep -q '^CFLAGS .*-O2 ' "$build/Makefile" || die "no optimisation in CFLAGS: $build/Makefile"
    if [ "$(cat "$build/.igx-stamp-opt" 2>/dev/null)" != O2 ]; then
        find "$build" -name '*.o' -not -path '*-windows/*' -delete
        echo O2 > "$build/.igx-stamp-opt"
    fi
    local slot_headers; slot_headers="$(cat "$WINE/include/wine/igx_slot_env.h" "$WINE/include/wine/igx_slot_heap.h" | shasum -a 256)"
    if [ "$(cat "$build/.igx-stamp-slot-env" 2>/dev/null)" != "$slot_headers" ]; then
        find "$build" -name '*.o' -not -path '*-windows/*' -delete
        printf '%s\n' "$slot_headers" > "$build/.igx-stamp-slot-env"
    fi
    if [ "$lane" = device ] || [ "$lane" = device-audio ] || [ "$lane" = device-i386 ] || [ "$lane" = device-i386-font ] || [ "$lane" = device-i386-tls ]; then
        sed -i.igx-bak -E 's|(-install_name @rpath/[A-Za-z0-9_.-]*)\.so|\1.dylib|g' "$build/Makefile"
        rm -f "$build/Makefile.igx-bak"
    fi
    if [ "$font" = 1 ]; then
        PATH="$LLVM_MINGW/bin:$PATH" make -C "$build" -j"$JOBS" dlls/win32u/win32u.so dlls/dwrite/dwrite.so 2>&1 | tee "$build/make.log"
        check_lane_flags "$build"
        local font_module="$build/dlls/win32u/win32u.so"
        [ -f "$font_module" ] || die "font-enabled win32u missing: $font_module"
        xcrun vtool -show-build "$font_module" | grep -q "platform $expected" || die "font win32u platform mismatch"
        grep -a -q 'FT_Init_FreeType' "$font_module" || die "win32u lacks FreeType backend"
        grep -Fq '#define SONAME_LIBFREETYPE "@rpath/libfreetype.6.dylib"' "$build/include/config.h" || \
            die "font configure SONAME is not app-portable"
        grep -a -Fq '@rpath/libfreetype.6.dylib' "$font_module" || die "win32u lacks portable FreeType SONAME"
        local dwrite_module="$build/dlls/dwrite/dwrite.so"
        [ -f "$dwrite_module" ] || die "font-enabled dwrite missing"
        xcrun vtool -show-build "$dwrite_module" | grep -q "platform $expected" || die "font dwrite platform mismatch"
        grep -a -q 'FT_Init_FreeType' "$dwrite_module" || die "dwrite lacks FreeType backend"
        grep -a -Fq '@rpath/libfreetype.6.dylib' "$dwrite_module" || die "dwrite lacks portable FreeType SONAME"
        echo "[build-wine] PASS font lane=$lane platform=$expected source=$(cat "$WINE/VERSION")"
        return
    fi
    if [ "$tls" = 1 ]; then
        PATH="$LLVM_MINGW/bin:$PATH" make -C "$build" -j"$JOBS" dlls/secur32/secur32.so 2>&1 | tee "$build/make.log"
        check_lane_flags "$build"
        local tls_module="$build/dlls/secur32/secur32.so"
        [ -f "$tls_module" ] || die "TLS secur32 missing"
        xcrun vtool -show-build "$tls_module" | grep -q "platform $expected" || die "TLS platform mismatch"
        grep -Fq '#define SONAME_LIBGNUTLS "@rpath/libgnutls.30.dylib"' "$build/include/config.h" || die "TLS SONAME mismatch"
        grep -a -Fq '@rpath/libgnutls.30.dylib' "$tls_module" || die "secur32 lacks portable GnuTLS SONAME"
        echo "[build-wine] PASS tls lane=$lane platform=$expected"
        return
    fi
    if [ "$i386" = 1 ]; then
        local i386_targets=(dlls/ntdll/ntdll.so dlls/wow64cpu/wow64cpu.so \
            dlls/win32u/win32u.so dlls/crypt32/crypt32.so \
            dlls/ws2_32/ws2_32.so dlls/dnsapi/dnsapi.so dlls/secur32/secur32.so dlls/d3d9/d3d9.so \
            dlls/d3d11/d3d11.so dlls/d3d12/d3d12.so
            dlls/winevulkan/winevulkan.so)
        [ "$lane" != macos-i386 ] || i386_targets+=(dlls/dwrite/dwrite.so)
        local i386_dll i386_leaf i386_names
        i386_names=$(wine_dll_names "$ROOT" i386 wine-i386-base-dlls wine-game-dlls)
        for i386_dll in $i386_names; do
            i386_targets+=("dlls/$i386_dll/i386-windows/$(wine_dll_leaf "$i386_dll")")
        done
        for i386_dll in $(wine_dll_names "$ROOT" i386 wine-programs); do
            i386_targets+=("programs/$i386_dll/i386-windows/$(wine_program_leaf "$i386_dll")")
        done
        i386_targets+=(dlls/winedmo/winedmo.so dlls/winegstreamer/winegstreamer.so dlls/winegstreamer/i386-windows/winegstreamer.dll)
        i386_targets+=(programs/notepad/i386-windows/notepad.exe programs/start/i386-windows/start.exe programs/msiexec/i386-windows/msiexec.exe programs/reg/i386-windows/reg.exe programs/regsvr32/i386-windows/regsvr32.exe dlls/stdole2.tlb/i386-windows/stdole2.tlb dlls/winspool.drv/i386-windows/winspool.drv)
        i386_targets+=(dlls/comctl32_v6/i386-windows/comctl32_v6.dll)
        i386_targets+=(dlls/wow64/aarch64-windows/wow64.dll \
            dlls/wow64win/aarch64-windows/wow64win.dll \
            dlls/wow64cpu/aarch64-windows/wow64cpu.dll \
            programs/cmd/i386-windows/cmd.exe)
        PATH="$LLVM_MINGW/bin:$PATH" make -C "$build" -k -j"$JOBS" \
            "${i386_targets[@]}" 2>&1 | tee "$build/make.log"
        check_lane_flags "$build"
        for i386_dll in $i386_names; do
            i386_leaf=$(wine_dll_leaf "$i386_dll")
            local i386_file="$build/dlls/$i386_dll/i386-windows/$i386_leaf"
            [ -f "$i386_file" ] || die "i386 PE missing: $i386_file"
            file "$i386_file" | grep -q 'Intel 80386' || die "not PE32 i386: $i386_file"
        done
        local i386_cmd="$build/programs/cmd/i386-windows/cmd.exe"
        [ -f "$i386_cmd" ] || die "i386 PE missing: $i386_cmd"
        file "$i386_cmd" | grep -q 'Intel 80386' || die "not PE32 i386: $i386_cmd"
        "$ROOT/scripts/verify-wine-i386-build.sh" "$build" "$expected"
        echo "[build-wine] PASS i386 lane=$lane platform=$expected source=$(cat "$WINE/VERSION")"
        return
    fi
    if [ "$audio" = 1 ]; then
        local audio_targets=(dlls/ntdll/ntdll.so dlls/winecoreaudio.drv/winecoreaudio.so)
        local audio_arch audio_dll
        for audio_arch in aarch64-windows x86_64-windows; do
            for audio_dll in ntdll kernel32 kernelbase ucrtbase advapi32 user32 ole32 oleaut32 version msacm32 winmm mmdevapi; do
                audio_targets+=("dlls/$audio_dll/$audio_arch/$audio_dll.dll")
            done
        done
        PATH="$LLVM_MINGW/bin:$PATH" make -C "$build" -k -j"$JOBS" \
            "${audio_targets[@]}" 2>&1 | tee "$build/make.log"
        check_lane_flags "$build"
        local audio_file="$build/dlls/winecoreaudio.drv/winecoreaudio.so"
        [ -f "$audio_file" ] || die "audio driver missing: $audio_file"
        local audio_platform
        audio_platform=$(xcrun vtool -show-build "$audio_file" | awk '/platform/{print $2;exit}')
        [ "$audio_platform" = "$expected" ] || die "audio platform=$audio_platform expected=$expected"
        otool -L "$audio_file" | grep -q AudioToolbox || die "audio driver lacks AudioToolbox"
        if [ "$expected" != MACOS ] && otool -L "$audio_file" | grep -q AudioUnit; then die "audio driver links unavailable AudioUnit framework"; fi
        for audio_arch in aarch64-windows x86_64-windows; do
            for audio_dll in version msacm32 winmm mmdevapi; do
                [ -f "$build/dlls/$audio_dll/$audio_arch/$audio_dll.dll" ] || \
                    die "audio PE consumer missing: $audio_arch/$audio_dll.dll"
            done
        done
        echo "[build-wine] PASS audio lane=$lane platform=$expected"
        return
    fi
    local targets=(
        loader/wine server/wineserver
        dlls/ntdll/ntdll.so dlls/win32u/win32u.so dlls/wineios.drv/wineios.so
        dlls/ws2_32/ws2_32.so dlls/crypt32/crypt32.so dlls/wined3d/wined3d.so dlls/opengl32/opengl32.so
        dlls/netapi32/netapi32.so dlls/winebus.sys/winebus.so dlls/nsiproxy.sys/nsiproxy.so
        dlls/winspool.drv/winspool.so
        dlls/winedmo/winedmo.so dlls/winegstreamer/winegstreamer.so
        dlls/d3d12/d3d12.so dlls/dxgi/dxgi.so dlls/d3d11/d3d11.so dlls/d3d9/d3d9.so dlls/dwrite/dwrite.so
        dlls/winevulkan/winevulkan.so
    )
    local nls_file
    for nls_file in "$WINE"/nls/*.nls; do
        targets+=("nls/${nls_file##*/}")
    done
    local arch dll
    for arch in aarch64-windows x86_64-windows; do
        for dll in ntdll kernel32 kernelbase ucrtbase msvcrt advapi32 sechost rpcrt4 \
            user32 gdi32 win32u imm32 combase coml2 ole32 oleaut32 ws2_32 wined3d opengl32 d3dcompiler_47 \
            iphlpapi netapi32 winhttp wtsapi32 dnsapi nsi netutils wkscli jsproxy crypt32 cryptbase bcrypt ncrypt cfgmgr32 secur32 dhcpcsvc userenv setupapi hal \
            apisetschema d3d12 dxgi d3d11 d3d9; do
            targets+=("dlls/$dll/$arch/$dll.dll")
        done
        for dll in shell32 shlwapi shcore comctl32 psapi wsock32 mswsock dbghelp imagehlp \
            dwrite wintrust wininet mpr schannel cryptnet rsaenh comdlg32 msimg32 compstui bcryptprimitives \
            dwmapi uxtheme dsrole wevtapi powrprof mf mfplat propsys rtworkq \
            mfreadwrite uiautomationcore oleacc pdh fontsub urlmon iertutil ndfapi \
            bluetoothapis cryptui winusb credui esent msctf wldap32 usp10 avrt xaudio2_9 msi cabinet sxs mspatcha odbccp32 advpack actxprxy atl100 wbemprox wmiutils windowscodecs d3dx9_43 d3dcompiler_43 d3dxof xinput1_3 msxml msxml2 msxml3 msvcr120 dxva2 dcomp dsound x3daudio1_7 xapofx1_5; do
            targets+=("dlls/$dll/$arch/$dll.dll")
        done
        for dll in msvcp140 concrt140 vcruntime140 xinput1_4 sspicli; do
            targets+=("dlls/$dll/$arch/$dll.dll")
        done
        if [ "$arch" = x86_64-windows ]; then
            targets+=("dlls/vcruntime140_1/$arch/vcruntime140_1.dll")
        fi
        targets+=("dlls/winspool.drv/$arch/winspool.drv" "dlls/stdole2.tlb/$arch/stdole2.tlb")
        targets+=("dlls/comctl32_v6/$arch/comctl32_v6.dll")
        targets+=("dlls/bthprops.cpl/$arch/bthprops.cpl")
        targets+=("dlls/normaliz/$arch/normaliz.dll")
            targets+=("programs/notepad/$arch/notepad.exe" "programs/cmd/$arch/cmd.exe" "programs/start/$arch/start.exe" "programs/msiexec/$arch/msiexec.exe" "programs/reg/$arch/reg.exe" "programs/regsvr32/$arch/regsvr32.exe")
        for dll in dinput8 hid wmvcore winegstreamer winedmo; do
            targets+=("dlls/$dll/$arch/$dll.dll")
        done
        for dll in mscoree gdiplus icmp; do
            targets+=("dlls/$dll/$arch/$dll.dll")
        done
        if [ "$lane" = macos ]; then
            for dll in icuin icuuc; do
                targets+=("dlls/$dll/$arch/$dll.dll")
            done
        fi
    done
    for dll in $(wine_dll_names "$ROOT" x86_64 wine-game-dlls); do
        targets+=("dlls/$dll/x86_64-windows/$(wine_dll_leaf "$dll")")
    done
    for dll in $(wine_dll_names "$ROOT" x86_64 wine-programs); do
        targets+=("programs/$dll/x86_64-windows/$(wine_program_leaf "$dll")")
    done
    targets+=(dlls/wow64/aarch64-windows/wow64.dll dlls/wow64cpu/aarch64-windows/wow64cpu.dll)
    targets+=(dlls/wow64win/aarch64-windows/wow64win.dll)
    for arch in aarch64-windows x86_64-windows; do
        targets+=("programs/services/$arch/services.exe" "programs/rpcss/$arch/rpcss.exe" \
            "programs/plugplay/$arch/plugplay.exe" "programs/winedevice/$arch/winedevice.exe" "dlls/ntoskrnl.exe/$arch/ntoskrnl.exe" \
            "dlls/winebus.sys/$arch/winebus.sys" "dlls/hidparse.sys/$arch/hidparse.sys" \
            "dlls/hidclass.sys/$arch/hidclass.sys" "dlls/nsiproxy.sys/$arch/nsiproxy.sys" \
            "dlls/winehid.sys/$arch/winehid.sys" "dlls/winexinput.sys/$arch/winexinput.sys")
    done
    if [ "${IGAMECX_WINE_FULL_BUILD:-0}" = 1 ]; then
        PATH="$LLVM_MINGW/bin:$PATH" make -C "$build" -k -j"$JOBS" 2>&1 | tee "$build/make.log"
        check_lane_flags "$build"
    else
        PATH="$LLVM_MINGW/bin:$PATH" make -C "$build" -k -j"$JOBS" "${targets[@]}" 2>&1 | tee "$build/make.log"
        check_lane_flags "$build"
    fi
    "$ROOT/scripts/link-wineserver.sh" "$build" "$triple" "$sdk" "$min_flag"
    "$ROOT/scripts/verify-wine-build.sh" "$build" "$expected"
}

case "$LANE" in
    tools) build_tools ;;
    macos|macos-audio|macos-i386|simulator|device|simulator-audio|device-audio|simulator-i386|device-i386|simulator-i386-font|device-i386-font|simulator-i386-tls|device-i386-tls) build_lane "$LANE" ;;
    all) build_tools; build_lane simulator; build_lane device ;;
    *) die "usage: $0 [tools|macos|macos-audio|macos-i386|simulator|device|simulator-audio|device-audio|simulator-i386|device-i386|simulator-i386-font|device-i386-font|simulator-i386-tls|device-i386-tls|all]" ;;
esac
