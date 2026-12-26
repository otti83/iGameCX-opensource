#!/usr/bin/env bash
set -euo pipefail
[ "$#" -eq 2 ] || { echo "usage: $0 BUILD EXPECTED_PLATFORM" >&2; exit 2; }
build=$1
expected=$2

root=$(cd "$(dirname "$0")/.." && pwd)
. "$root/scripts/wine-dll-list.sh"
selected_dlls=$(wine_dll_names "$root" i386 wine-i386-base-dlls wine-game-dlls)
selected_dlls_flat=$(echo "$selected_dlls" | tr '\n' ' ')
selected_count=$(printf '%s\n' $selected_dlls | wc -l | tr -d ' ')

for native in dlls/ntdll/ntdll.so dlls/wow64cpu/wow64cpu.so \
    dlls/win32u/win32u.so dlls/crypt32/crypt32.so \
    dlls/ws2_32/ws2_32.so dlls/dnsapi/dnsapi.so dlls/secur32/secur32.so dlls/d3d9/d3d9.so \
    dlls/d3d11/d3d11.so dlls/d3d12/d3d12.so; do
    file="$build/$native"
    [ -f "$file" ] || { echo "[verify-wine-i386] missing $native" >&2; exit 4; }
    platform=$(xcrun vtool -show-build "$file" | awk '/platform/{print $2;exit}')
    [ "$platform" = "$expected" ] || {
        echo "[verify-wine-i386] $native platform=$platform expected=$expected" >&2
        exit 5
    }
done

for dll in $selected_dlls; do
    file="$build/dlls/$dll/i386-windows/$(wine_dll_leaf "$dll")"
    [ -f "$file" ] || { echo "[verify-wine-i386] missing i386 PE $(wine_dll_leaf "$dll")" >&2; exit 6; }
    file "$file" | grep -q 'Intel 80386' || {
        echo "[verify-wine-i386] not PE32 i386: $file" >&2
        exit 7
    }
done
file "$build/dlls/comctl32_v6/i386-windows/comctl32_v6.dll" | grep -q 'Intel 80386' || {
    echo '[verify-wine-i386] missing PE32 Common Controls v6 producer' >&2; exit 7;
}
v6_imports=$(xcrun llvm-objdump --private-headers "$build/dlls/comctl32_v6/i386-windows/comctl32_v6.dll" | awk '/DLL Name:/{print tolower($3)}')
while read -r imported; do
    [ -n "$imported" ] || continue
    imported=${imported%.dll}
    case " $selected_dlls_flat " in
        *" $imported "*) ;;
        *) echo "[verify-wine-i386] Common Controls v6 imports unstaged $imported.dll" >&2; exit 7 ;;
    esac
done <<< "$v6_imports"

cmd="$build/programs/cmd/i386-windows/cmd.exe"
[ -f "$cmd" ] || { echo "[verify-wine-i386] missing i386 PE cmd.exe" >&2; exit 10; }
file "$cmd" | grep -q 'Intel 80386' || {
    echo "[verify-wine-i386] not PE32 i386: $cmd" >&2
    exit 11
}
cmd_imports=$(xcrun llvm-objdump --private-headers "$cmd" | awk '/DLL Name:/{print tolower($3)}')
while read -r imported; do
    [ -n "$imported" ] || continue
    imported=${imported%.dll}
    case " $selected_dlls_flat " in
        *" $imported "*) ;;
        *) echo "[verify-wine-i386] cmd.exe imports unstaged $imported.dll" >&2; exit 12 ;;
    esac
done <<< "$cmd_imports"

selected_leaves=" $(for dll in $selected_dlls; do wine_dll_leaf "$dll"; done | tr '\n' ' ') comctl32_v6.dll "
for dll in $selected_dlls; do
    file="$build/dlls/$dll/i386-windows/$(wine_dll_leaf "$dll")"
    imports=$(xcrun llvm-objdump --private-headers "$file" | awk '/DLL Name:/{print tolower($3)}')
    while read -r imported; do
        [ -n "$imported" ] || continue
        case "$selected_leaves" in
            *" $imported "*) ;;
            *) [ "$imported" = winspool.drv ] && continue
               echo "[verify-wine-i386] $dll imports unstaged $imported" >&2; exit 9 ;;
        esac
    done <<< "$imports"
done

for extra in programs/start/i386-windows/start.exe programs/msiexec/i386-windows/msiexec.exe programs/reg/i386-windows/reg.exe programs/regsvr32/i386-windows/regsvr32.exe dlls/stdole2.tlb/i386-windows/stdole2.tlb dlls/winspool.drv/i386-windows/winspool.drv; do
    file="$build/$extra"
    [ -f "$file" ] || exit 13
    file "$file" | grep -q 'Intel 80386' || exit 13
    imports=$(xcrun llvm-objdump --private-headers "$file" | awk '/DLL Name:/{print tolower($3)}')
    while read -r imported; do
        [ -n "$imported" ] || continue
        imported=${imported%.dll}
        case " $selected_dlls_flat " in
            *" $imported "*) ;;
            *) echo "[verify-wine-i386] installer dependency is unstaged: $imported" >&2; exit 13 ;;
        esac
    done <<< "$imports"
done

for dll in wow64 wow64win wow64cpu; do
    file="$build/dlls/$dll/aarch64-windows/$dll.dll"
    [ -f "$file" ] || { echo "[verify-wine-i386] missing ARM64 PE $dll.dll" >&2; exit 8; }
done

echo "[verify-wine-i386] PASS build=$build platform=$expected selected-pe-count=$selected_count cmd-exe=PASS io+gui+steam+java+desktop-set=PASS"
