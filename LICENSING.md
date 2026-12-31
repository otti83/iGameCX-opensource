# Licences

**Wine and our changes to it** (`vendor/wine`): GNU Lesser General Public License, version 2.1 or (at your option) any later
version. The text is in [`vendor/wine/COPYING.LIB`](vendor/wine/COPYING.LIB), Wine's notice in `vendor/wine/LICENSE`, and
notices for code Wine includes in `vendor/wine/NOTICES.md`. Files we added that carry no notice of their own are

> Copyright (C) 2026 iGameCX project. This library is free software; you can redistribute it and/or modify it under the terms
> of the GNU Lesser General Public License as published by the Free Software Foundation; either version 2.1 of the License,
> or (at your option) any later version. It is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY;
> without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.

`vendor/wine/CHANGES.iGameCX` marks them "added". `dlls/wineios.drv` is based on Wine's `dlls/wineandroid.drv`.

**FFmpeg** (`vendor/ffmpeg-deps`): the unmodified release archive, LGPL 2.1 or later as configured by `scripts/build-ffmpeg.sh`
(no `--enable-gpl`, `--enable-version3` or `--enable-nonfree`). **dav1d** (same place): the unmodified release archive, BSD 2-Clause.

**GnuTLS, Nettle, GMP** (`vendor/gnutls-deps/distfiles`): the unmodified release archives; each contains its licence.

**D12MT headers** (`vendor/d12mt/include`): `d12mt_*.h` are MIT (`vendor/d12mt/LICENSES/MIT.txt`). The headers in `vkd3d`,
`vkd3d11` and `vkd3d9` are LGPL 2.1 or later (`vendor/d12mt/LICENSES/LGPL-2.1-or-later.txt`): Direct3D headers from
[vkd3d-proton](https://github.com/HansKristian-Work/vkd3d-proton) (commit `f1338a56c0c`) and from mingw-w64, which has them
from Wine, generated from those projects' IDL files.

**Build scripts and configuration** (`scripts`, `config`): LGPL 2.1 or later, like Wine.

FreeType, which `scripts/fetch.sh` downloads, is under the FreeType License. It is not part of this repository.
