#!/usr/bin/env bash
set -euo pipefail
[ "$#" -eq 4 ] || { echo "usage: $0 BUILD TRIPLE SDK MIN_FLAG" >&2; exit 2; }
BUILD=$1; TRIPLE=$2; SDK=$3; MIN_FLAG=$4
mapfile=()
while IFS= read -r -d '' object; do mapfile+=("$object"); done < <(find "$BUILD/server" -maxdepth 1 -name '*.o' -type f -print0 | sort -z)
[ "${#mapfile[@]}" -gt 0 ] || { echo "[link-wineserver] no server objects" >&2; exit 3; }
xcrun clang -dynamiclib -Wl,-headerpad_max_install_names -target "$TRIPLE" -isysroot "$SDK" -arch arm64 "$MIN_FLAG" \
    -install_name @rpath/libwineserver.dylib -o "$BUILD/server/libwineserver.dylib" \
    "${mapfile[@]}" -lpthread -framework IOSurface -framework CoreFoundation -lbsm
