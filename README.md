# iGameCX: source of the LGPL components

iGameCX is an iOS app that runs Windows programs. It contains a modified version of [Wine](https://www.winehq.org) and
unmodified builds of GnuTLS, Nettle and GMP. This repository holds the source code of those components as used in the app,
with the scripts that build them.

**This version: iGameCX 0.1.0 (build 1).** Each release of the app has a tag here (`v0.1.0`).

| Component | Version | Where | Licence |
|---|---|---|---|
| Wine | wine-12.0-rc3 with our changes | `vendor/wine` | LGPL 2.1 or later |
| GnuTLS | 3.8.13, unmodified | `vendor/gnutls-deps/distfiles` | LGPL 2.1 or later |
| Nettle | 3.10.2, unmodified | `vendor/gnutls-deps/distfiles` | LGPL 3 or later, or GPL 2 or later |
| GMP | 6.3.0, unmodified | `vendor/gnutls-deps/distfiles` | LGPL 3 or later, or GPL 2 or later |
| D12MT interface headers | as used by Wine's d3d9, d3d11, d3d12 | `vendor/d12mt/include` | MIT; `vkd3d*` LGPL 2.1 or later |

See [LICENSING.md](LICENSING.md) for the details.

## What we changed in Wine

The first commit is Wine as released (`wine-12.0-rc3`, commit `c8cb72863a24` of https://gitlab.winehq.org/wine/wine), the second
one has our changes, so `git diff HEAD~1 -- vendor/wine` on the tag shows all of them.
[`vendor/wine/CHANGES.iGameCX`](vendor/wine/CHANGES.iGameCX) lists every changed file with the date of its last change.

iGameCX is not affiliated with the Wine project. Please report problems with this version here, not to Wine.

## Build

Needs a Mac with Apple silicon, Xcode (built with 27.3) and, from Homebrew, `bison cmake ninja pkg-config python3`.

```sh
bash scripts/fetch.sh          # the Windows compiler (llvm-mingw) and FreeType, from their public sites
bash scripts/build.sh          # for iPhone and iPad; "simulator" for the iOS Simulator
```

The results are in `vendor/wine/build-ios-*` and `vendor/gnutls-deps/prefix-ios-*`. The app takes its libraries from:

| Build directory | Used for |
|---|---|
| `build-ios-device` | the Windows (PE) modules for ARM64 and x86-64, `libwineserver`, the native libraries not named below |
| `build-ios-device-i386` | the i386 modules, WoW64, and the native `ntdll`, `wow64cpu`, `crypt32`, `ws2_32`, `dnsapi`, `d3d9`, `d3d11`, `d3d12` |
| `build-ios-device-i386-font` | native `win32u` and `dwrite` (with FreeType) |
| `build-ios-device-i386-tls` | native `secur32` (with GnuTLS) |
| `build-ios-device-audio` | native `winecoreaudio`, and the ARM64 and x86-64 modules `mmdevapi`, `version`, `winmm`, `msacm32` |

iOS runs only signed code, so the code of the ARM64 modules `ntdll`, `wow64`, `wow64win`, `wow64cpu` and `win32u` is also put
into a library: `python3 scripts/gen-signed-text.py X.dll --sdk "$(xcrun --sdk iphoneos --show-sdk-path)" --out X.dll.text.dylib`.

`config/wine-seed` has the registry the app starts with, mostly made from Wine's own registration data by
`scripts/make-com-seed.py`.

In the App Store build each native library is a framework inside `iGameCX.app/Frameworks`; the names are explained in
`vendor/wine/include/wine/igx_fw.h`.

## What is not here

The app's other parts are separate libraries and are not in this repository: the app itself, the CPU emulation, and D12MT,
which runs Direct3D on Metal (only its interface headers are here). Wine loads them at run time. What is here builds without
them, but Wine cannot run x86 programs on an iPhone without a CPU emulation library.

## Notes on 0.1.0

- Our comments are left out; the code is the same.
- `dlls/wow64cpu/Makefile.in` differs from the source the app was built from in one line: `ENABLE_ARCHS` was `x86_64`, with
  which a clean build makes no ARM64 `wow64cpu`.
- The ARM64 `wow64cpu` in the app was built before the update from Wine 11.22 to 12.0-rc3. The source it was built from is the one
  here with [`patches/wow64cpu-0.1.0.patch`](patches/wow64cpu-0.1.0.patch) applied. The patch changes the load address and
  three instructions of code that is compiled for x86-64 only.
- The build scripts are newer than the app: they check more, but build the same modules with the same options.
