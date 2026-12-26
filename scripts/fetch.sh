#!/usr/bin/env bash
# What the build needs besides this repository, from the projects' public sites: the Windows compiler and FreeType.
set -euo pipefail
cd "$(dirname "$0")/.."
name=llvm-mingw-20260505-ucrt-macos-universal
if [ ! -x .local/toolchains/llvm-mingw/bin/aarch64-w64-mingw32-clang ]; then
    mkdir -p .local/download .local/toolchains; rm -rf .local/toolchains/llvm-mingw
    curl -fL --retry 3 -o .local/download/$name.tar.xz https://github.com/mstorsjo/llvm-mingw/releases/download/20260505/$name.tar.xz
    echo "050379de888f0c843787819dadf183df3693330a5724643919e9121f16355295  .local/download/$name.tar.xz" | shasum -a 256 -c -
    tar -xf .local/download/$name.tar.xz -C .local/toolchains; mv .local/toolchains/$name .local/toolchains/llvm-mingw
fi
commit=42608f77f20749dd6ddc9e0536788eaad70ea4b5   # 2.13.3
if [ "$(git -C vendor/freetype rev-parse HEAD 2>/dev/null || true)" != $commit ] || [ ! -d vendor/freetype/.git ]; then
    [ ! -e vendor/freetype ] || { echo "vendor/freetype is there but is not FreeType 2.13.3; move it away" >&2; exit 1; }
    git init -q vendor/freetype
    git -C vendor/freetype fetch -q --depth 1 https://github.com/freetype/freetype.git $commit
    git -C vendor/freetype -c advice.detachedHead=false checkout -q --detach $commit
fi
echo "ready: scripts/build.sh"
