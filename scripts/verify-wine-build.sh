#!/usr/bin/env bash
set -euo pipefail
[ "$#" -eq 2 ] || { echo "usage: $0 BUILD EXPECTED_PLATFORM" >&2; exit 2; }
BUILD=$1; EXPECTED=$2
required=(
    dlls/ntdll/ntdll.so
    dlls/win32u/win32u.so
    dlls/dwrite/dwrite.so
    dlls/wineios.drv/wineios.so
    dlls/ws2_32/ws2_32.so
    dlls/wined3d/wined3d.so
    dlls/opengl32/opengl32.so
    dlls/netapi32/netapi32.so
    dlls/winspool.drv/winspool.so
    dlls/winebus.sys/winebus.so
    dlls/nsiproxy.sys/nsiproxy.so
    server/libwineserver.dylib
    loader/wine
    nls/locale.nls
    nls/l_intl.nls
    nls/sortdefault.nls
)
[ "$EXPECTED" != IOSSIMULATOR ] || required+=(server/wineserver)
for rel in "${required[@]}"; do
    file="$BUILD/$rel"
    [ -f "$file" ] || { echo "[verify-wine] missing $rel" >&2; exit 4; }
    case "$rel" in
        *.so|*.dylib|loader/wine|server/wineserver)
            platform=$(xcrun vtool -show-build "$file" | awk '/platform/{print $2; exit}')
            [ "$platform" = "$EXPECTED" ] || { echo "[verify-wine] $rel platform=$platform expected=$EXPECTED" >&2; exit 5; }
            ;;
    esac
    forbidden='MoltenVK|Vulkan'
    [ "$EXPECTED" = MACOS ] || forbidden="$forbidden|/Versions/A/|CoreServices"
    if file "$file" | grep -q Mach-O && otool -L "$file" | grep -Eq "$forbidden"; then
        echo "[verify-wine] forbidden dependency in $rel" >&2
        otool -L "$file" >&2
        exit 6
    fi
done
for arch in aarch64-windows x86_64-windows; do
    for dll in ntdll kernel32 kernelbase ucrtbase msvcrt advapi32 sechost rpcrt4 \
        user32 gdi32 win32u imm32 combase coml2 ole32 oleaut32 ws2_32 wined3d opengl32 d3dcompiler_47 \
        iphlpapi netapi32 winhttp wtsapi32 dnsapi nsi netutils wkscli jsproxy crypt32 cryptbase bcrypt ncrypt cfgmgr32 secur32 dhcpcsvc userenv setupapi hal \
        apisetschema d3d12 dxgi d3d11 d3d9; do
        file="$BUILD/dlls/$dll/$arch/$dll.dll"
        [ -f "$file" ] || { echo "[verify-wine] missing required PE $arch/$dll.dll" >&2; exit 7; }
    done
    for dll in shell32 shlwapi shcore comctl32 psapi wsock32 mswsock dbghelp imagehlp \
        dwrite wintrust wininet mpr schannel cryptnet rsaenh comdlg32 msimg32 compstui bcryptprimitives \
        dwmapi uxtheme dsrole wevtapi powrprof mf mfplat propsys rtworkq \
        mfreadwrite uiautomationcore oleacc pdh fontsub urlmon iertutil ndfapi \
        bluetoothapis cryptui winusb credui esent dinput8 hid wmvcore wldap32 usp10 avrt xaudio2_9 msi cabinet sxs mspatcha odbccp32 advpack actxprxy atl100 wbemprox xinput1_3 msxml msxml2 msxml3; do
        [ -f "$BUILD/dlls/$dll/$arch/$dll.dll" ] || {
            echo "[verify-wine] missing Steam PE $arch/$dll.dll" >&2; exit 7;
        }
    done
    [ -f "$BUILD/dlls/winspool.drv/$arch/winspool.drv" ] || exit 7
    [ -f "$BUILD/dlls/stdole2.tlb/$arch/stdole2.tlb" ] || exit 7
    [ -f "$BUILD/dlls/bthprops.cpl/$arch/bthprops.cpl" ] || exit 7
    if [ "$arch" = x86_64-windows ]; then
        file "$BUILD/dlls/comctl32_v6/$arch/comctl32_v6.dll" | grep -q 'x86-64' || {
            echo '[verify-wine] missing AMD64 Common Controls v6 producer' >&2; exit 7;
        }
    fi
    count=$(find "$BUILD/dlls" -path "*/$arch/*.dll" -type f | wc -l | tr -d ' ')
    echo "[verify-wine] $arch PE DLLs=$count required-set=PASS"
done
for dll in wow64 wow64win wow64cpu; do
    file="$BUILD/dlls/$dll/aarch64-windows/$dll.dll"
    [ -f "$file" ] || { echo "[verify-wine] missing required ARM64 PE $dll.dll" >&2; exit 7; }
done
for arch in aarch64-windows x86_64-windows; do
    cmd="$BUILD/programs/cmd/$arch/cmd.exe"
    [ -f "$cmd" ] || { echo "[verify-wine] missing $arch/cmd.exe" >&2; exit 9; }
    case "$arch" in
        aarch64-windows) file "$cmd" | grep -q 'Aarch64' || { echo "[verify-wine] cmd.exe is not ARM64" >&2; exit 9; } ;;
        x86_64-windows) file "$cmd" | grep -q 'x86-64' || { echo "[verify-wine] cmd.exe is not AMD64" >&2; exit 9; } ;;
    esac
    cmd_imports=$(xcrun llvm-objdump --private-headers "$cmd" | awk '/DLL Name:/{print tolower($3)}')
    while read -r imported; do
        [ -n "$imported" ] || continue
        imported=${imported%.dll}
        [ -f "$BUILD/dlls/$imported/$arch/$imported.dll" ] || {
            echo "[verify-wine] cmd.exe imports missing $arch/$imported.dll" >&2; exit 9;
        }
    done <<< "$cmd_imports"
    for exe in services rpcss plugplay winedevice start msiexec reg regsvr32; do
        [ -f "$BUILD/programs/$exe/$arch/$exe.exe" ] || { echo "[verify-wine] missing $arch/$exe.exe" >&2; exit 9; }
    done
    [ -f "$BUILD/dlls/ntoskrnl.exe/$arch/ntoskrnl.exe" ] || { echo "[verify-wine] missing $arch/ntoskrnl.exe" >&2; exit 9; }
    for driver in winebus hidparse hidclass nsiproxy winehid winexinput; do
        [ -f "$BUILD/dlls/$driver.sys/$arch/$driver.sys" ] || {
            echo "[verify-wine] missing $arch/$driver.sys" >&2
            exit 9
        }
    done
    [ -f "$BUILD/dlls/hidparse.sys/$arch/hidparse.sys" ] || { echo "[verify-wine] missing $arch/hidparse.sys" >&2; exit 9; }
done
nls_count=$(find "$BUILD/nls" -maxdepth 1 -name '*.nls' \( -type f -o -type l \) | wc -l | tr -d ' ')
[ "$nls_count" -ge 76 ] || { echo "[verify-wine] incomplete NLS set: $nls_count (expected >=76)" >&2; exit 8; }
echo "[verify-wine] NLS tables=$nls_count complete-set=PASS"
echo "[verify-wine] PASS build=$BUILD platform=$EXPECTED"
