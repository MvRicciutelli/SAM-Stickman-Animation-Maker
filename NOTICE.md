# Third-party notices

SAM itself is distributed under the PolyForm Strict License 1.0.0, with
additional permissions that allow any use, commercial included —
see [LICENSE](LICENSE). It is a proprietary (source-available, freeware)
application, which the LGPLv3 expressly permits for a work that merely links
against LGPL libraries. The notices below cover the third-party components it
is built with, and the third-party brushes and patterns installed with it.
The application shows this file under **Help ▸ Third-party notices**.

## Bundled brushes and patterns

The installer copies these collections into `Documents\SAM\Brushes` and
`Documents\SAM\myPatterns` (on Linux, SAM itself copies them from the AppImage into
`~/Documents/SAM` at startup). They are **third-party works, not part of SAM, and
not covered by SAM's PolyForm Strict license**: each stays under its own license,
below, and anyone may use, copy, modify and share it under those terms, inside
or outside SAM. A credits file with the same information sits next to them
(`Brushes\Bundled brushes - credits and licenses.txt`, and a `License.txt` in
each pattern folder).

| Collection | Author | License | Source |
|---|---|---|---|
| Kenney Pattern Pack 1.1 (84 tiles, unmodified) | Kenney | CC0 1.0 | <https://kenney.nl/assets/pattern-pack> |
| Seamless Pattern Pack (unmodified, sorted into subfolders) | n4 | CC0 1.0 | <https://opengameart.org/content/seamless-pattern-pack> |
| Popple Cartography Brushes 2.1 (.abr, unmodified) | K. M. Alexander | CC0 1.0 | <https://kmalexander.com> |
| David Revoy 2023-01 (converted from Krita) | David Revoy | CC0 1.0 | <https://www.davidrevoy.com/article953/krita-brushes-2023-01-bundle> |
| Nylnook v1.1 (converted from Krita) | Camille Bissuel (Nylnook) | CC0 1.0 | <https://github.com/nylnook/nylnook-krita-brushes> |
| Nylnook v2 Generic Pen (converted from Krita) | Camille Bissuel (Nylnook) | CC0 1.0 | <https://github.com/nylnook/nylnook-krita-brushes> |

The `Pixel screentones` pattern folder is SAM's own work, not third-party, and is
covered by SAM's license (so it has no row above and no `License.txt`).

- The three Krita collections were converted from their `.bundle` files by SAM's
  own brush importer. Krita's pressure curves, textures, blending modes and
  non-pixel engines were left out, and tips larger than 512 px were downscaled.
- Nylnook v1.1's "Nylnook Airbrush" preset is **deliberately not included**: its
  tip (`cazu-spray.gbr`) is from Pablo Cazorla's brush set, for which no
  license could be verified.
- Several tips in the David Revoy and Nylnook v1.1 collections are identical to
  tips in Krita's default resources. Krita's bundles label those CC0, but
  Krita's data README says the `.gbr`/`.gih`/`.vbr` brushes shipped with Krita
  come from David Revoy's "Chaos and Evolutions" set and Ramon Miranda's "GIMP
  Paint Studio" under **CC BY 3.0** (attributed to David Revoy and the Blender
  Foundation). To satisfy either reading, they are credited that way here and in
  the credits file: by David Revoy and Ramon Miranda, used under
  [CC BY 3.0](https://creativecommons.org/licenses/by/3.0/), converted to SAM's
  format. No other terms are imposed on them.

## Qt

SAM is built against **Qt 6.6.1** (`core`, `gui`, `widgets`, `network`, plus the
`svg` image and icon plugins `windeployqt` adds; on Linux, linuxdeploy-plugin-qt
deploys `core`, `gui`, `widgets`, `network`, `dbus`, `xcbqpa`, `opengl` and `svg`, plus the
platform, input-context, xdg-desktop-portal, xcb-gl, image-format, icon-engine and TLS
plugins), used under the **GNU Lesser General Public License v3** (LGPLv3). The full license
text is included at [LICENSES/LGPLv3.txt](LICENSES/LGPLv3.txt), together with
the [GPLv3](LICENSES/GPLv3.txt) it incorporates by reference — LGPLv3 §4(b)
requires both to accompany the combined work.

- Qt is linked **dynamically** — the Qt shared libraries (`Qt6Core.dll`,
  `Qt6Gui.dll`, `Qt6Widgets.dll`, etc.; `libQt6*.so` inside the Linux AppImage)
  ship alongside the executable and are not modified or statically linked in.
- Qt's own source code is available from The Qt Company at
  <https://download.qt.io/official_releases/qt/> (this build: the 6.6.1
  release archive).
- Qt has not been patched; no source obligation beyond linking to the above
  applies.
- SAM reads Krita bundles through `QZipReader`, a Qt-internal class
  (`core-private`). It is still dynamic linking against the unmodified
  library, so nothing above changes; it only means a replacement Qt must be
  interface-compatible with 6.6.1 (a modified or rebuilt 6.6.1, which is what
  LGPLv3 §4(d)(1) asks to keep working) rather than any later release.
- The Qt binaries contain third-party code of their own, which keeps its own
  licenses rather than Qt's — see the next section.
- Qt copyright notices are not stripped from the shipped binaries or
  installer. The application's **Help ▸ About** dialog names Qt, its copyright
  holder and where these license texts are found (LGPLv3 §4(a) and §4(c),
  the latter applying because that dialog displays copyright notices during
  execution), and **Help ▸ About Qt** shows Qt's own version and license
  information at runtime.
- Users are expressly permitted to modify, rebuild and replace the Qt
  libraries, to relink SAM against their own build of them, and to
  reverse engineer SAM as far as needed to debug such changes —
  see "Additional permissions" in [LICENSE](LICENSE). LGPLv3 §4 requires that
  the application's own terms not restrict this, so that grant is a
  compliance requirement rather than a courtesy.
- "Qt" and the Qt logo are trademarks of The Qt Company Ltd. This project is
  an independent application built with Qt and is not endorsed by or
  affiliated with The Qt Company.

## Third-party code inside the Qt libraries

The Qt Company builds code by other authors into the Qt libraries and plugins
shipped with SAM (`Qt6Core`, `Qt6Gui`, `Qt6Network`, `Qt6Svg`, the image-format
plugins). That code is **not** covered by Qt's LGPL; it stays under its authors'
licenses, several of which require their notices to accompany every binary copy.
The complete notices and license texts are in
[LICENSES/Qt-third-party-notices.txt](LICENSES/Qt-third-party-notices.txt), reproduced
from Qt 6.6.1's own documentation ("Licenses Used in Qt"), and are shown in full
under **Help ▸ Third-party notices**.

Acknowledgements these licenses ask for in the documentation:

- Portions of this software are copyright © 1996-2023 The FreeType Project
  (<https://freetype.org>). All rights reserved. This software is based in part
  on the work of the FreeType Team.
- This software is based in part on the work of the Independent JPEG Group.
- Unicode data: Copyright © 1991-2022 Unicode, Inc. All rights reserved.
  Distributed under the Terms of Use in <https://www.unicode.org/copyright.html>.

| License | Components |
|---|---|
| FreeType License (FTL) | FreeType 2.13.2, its anti-aliasing rasterizer |
| IJG, BSD-3-Clause, Zlib | libjpeg-turbo 3.0.1 (JPEG image plugin) |
| libpng License | libpng 1.6.40 |
| Zlib | zlib 1.3, FreeType's zlib module |
| BSD-3-Clause / BSD-2-Clause | PCRE2 10.42 and its JIT compiler, double-conversion 3.3.0, libpsl, SHA-384/512 (RFC 6234), SHA-3 endian helper, Easing Equations (Robert Penner), Adobe Glyph List, IAccessible2 IDL |
| MIT | HarfBuzz 8.3.0, MD4C 0.4.8, TinyCBOR 0.6.0, Pixman 0.17.12, D3D12 and Vulkan Memory Allocators, D3D12 mipmap generator, OpenGL headers, WebGradients, FreeType BDF driver |
| Unicode-DFS-2016 | Unicode Character Database and CLDR locale data |
| MPL-2.0 | The Public Suffix List data (Qt Network) |
| HPND | XSVG (Qt SVG) |
| ICC License | sRGB colour profile |
| CC0 / public domain | BLAKE2, MD4, MD5, SHA-1, SHA-3 (Keccak), SipHash |

The Public Suffix List is the one component under a file-level copyleft
(MPL-2.0 §3.2): its source form is available from
<https://github.com/publicsuffix/list>, and the exact copy compiled into
`Qt6Network.dll` is `qtbase/src/3rdparty/libpsl/psl_data.cpp` in the Qt 6.6.1
source archive linked above. It is unmodified, and nothing in SAM's terms limits
anyone's rights in it.

## MinGW runtime (Windows builds)

Windows builds ship the GCC runtime (`libgcc_s_seh-1.dll`, `libstdc++-6.dll`),
distributed under GPLv3 with the GCC Runtime Library Exception
([LICENSES/GCC-RUNTIME-LIBRARY-EXCEPTION.txt](LICENSES/GCC-RUNTIME-LIBRARY-EXCEPTION.txt)),
which permits linking into non-GPL applications without imposing a
source-distribution requirement on this project.

`libwinpthread-1.dll` is **not** under that exception: it is MIT-licensed with
parts under a BSD license, both of which require their notice to accompany the
binary — see [LICENSES/winpthreads-COPYING.txt](LICENSES/winpthreads-COPYING.txt).
The MinGW-w64 startup code linked into `SAM.exe` is covered by
[LICENSES/MinGW-w64-runtime-COPYING.txt](LICENSES/MinGW-w64-runtime-COPYING.txt).

## Linux AppImage

The Linux build ships as an AppImage, built on Ubuntu 22.04. linuxdeploy, its Qt plugin and
appimagetool pack it; they are build tools, and nothing of them is part of the program.
Besides Qt (LGPLv3, above) it bundles the libraries below, unmodified. The build script
refuses to package any file that is not on its allowlist, and **no GPL-only component is
bundled**. The full license texts are in
[LICENSES/Linux-bundled-libraries.txt](LICENSES/Linux-bundled-libraries.txt) (copied verbatim
from the Debian/Ubuntu copyright files and the upstream projects) and
[LICENSES/LGPLv2.1.txt](LICENSES/LGPLv2.1.txt). Both are shown under
**Help ▸ Third-party notices**. The GCC runtime and winpthreads notices in this file describe
the Windows build only.

| Component | Version | License | Files |
|---|---|---|---|
| ICU (shipped with Qt) | 56.1 | ICU License (MIT-style) | `libicudata`, `libicui18n`, `libicuuc` `.so.56` |
| GLib (needed by Qt Core itself) | 2.72 | LGPL-2.1-or-later | `libglib-2.0`, `libgthread-2.0` |
| libsystemd (pulled in by libdbus) | 249 | LGPL-2.1-or-later | `libsystemd` |
| Libgcrypt (pulled in by libdbus) | 1.9 | LGPL-2.1-or-later | `libgcrypt` |
| keyutils (pulled in by MIT Kerberos, which Qt Network links) | 1.6.1 | LGPL-2.1-or-later | `libkeyutils` |
| PCRE | 8.39 | BSD-3-Clause | `libpcre` |
| D-Bus library | 1.12 | AFL-2.1 or GPL-2.0+, used under AFL-2.1 | `libdbus-1` |
| libcap | 2.44 | BSD-3-Clause or GPL-2, used under BSD-3-Clause | `libcap` |
| LZ4 | 1.9.3 | BSD-2-Clause | `liblz4` |
| liblzma | 5.2.5 | public domain | `liblzma` |
| Zstandard | 1.4.8 | BSD-3-Clause or GPL-2, used under BSD-3-Clause | `libzstd` |
| MIT Kerberos | 1.19 | MIT/BSD-style | `libgssapi_krb5`, `libkrb5`, `libk5crypto`, `libkrb5support` |
| libxcb | 1.14 | MIT/X11 | `libxcb*` |
| xcb-util 0.4.0, -cursor 0.1.1, -wm 0.4.1, -image 0.4.0, -keysyms 0.4.0, -renderutil 0.3.9 | as listed | MIT/X11 | `libxcb-util`, `libxcb-cursor`, `libxcb-icccm`, `libxcb-image`, `libxcb-keysyms`, `libxcb-render-util` |
| libxkbcommon | 1.4.0 | MIT | `libxkbcommon`, `libxkbcommon-x11` |
| libXau, libXdmcp (pulled in by libxcb) | 1.0.9, 1.1.3 | MIT/X11 | `libXau`, `libXdmcp` |
| libbsd, libmd (pulled in by libXdmcp) | 0.11.5, 1.0.4 | BSD-style, ISC, Expat, Beerware, public domain (per file) | `libbsd`, `libmd` |
| Brotli decoder | 1.0.9 | MIT | `libbrotlicommon`, `libbrotlidec` |
| libpng | 1.6.37 | libpng License | `libpng16` |

The GLib, libsystemd, Libgcrypt and keyutils rows are the unmodified Ubuntu 22.04 binaries,
under the LGPL-2.1.

### AppImage runtime

The start of the AppImage file is the AppImage runtime (type2-runtime 20251108, MIT). It
is a separate program that mounts the file system image and starts SAM; it is not linked
into SAM. It statically links these components:

| Component | Version | License |
|---|---|---|
| libfuse | 3.15.0 (with the runtime project's `mount.c` patch) | LGPL-2.1 |
| squashfuse | 0.5.2 | BSD-2-Clause |
| Zstandard | Alpine Linux package used to build the runtime | BSD-3-Clause |
| zlib | Alpine Linux package used to build the runtime | Zlib |
| mimalloc | Alpine Linux package used to build the runtime | MIT |
| musl libc | Alpine Linux package used to build the runtime | MIT |

### LGPL-2.1 source and relinking

LGPL-2.1 §4 requires the source to be offered from the same place as the binary. Each
release therefore carries a second asset next to the AppImage, `SAM-x86_64-LGPL-sources.tar`,
on the same release page. It holds the Ubuntu source packages of the bundled LGPL-2.1
libraries (GLib, libsystemd, Libgcrypt, keyutils), `fuse-3.15.0.tar.xz` and the type2-runtime
20251108 source tree, which includes the libfuse patch. Qt's source stays available from
<https://download.qt.io/official_releases/qt/> as above.

To replace one of these libraries or Qt, extract the AppImage with
`./SAM-x86_64.AppImage --appimage-extract`, replace the libraries under
`squashfs-root/usr/lib`, then start `squashfs-root/AppRun`. "The LGPL libraries" in
[LICENSE](LICENSE) means Qt plus the LGPL-2.1 libraries above, so the permissions to
relink, replace and reverse engineer apply to all of them.

## Installer

The Windows installer is built with Inno Setup, Copyright (C) 1997-2026 Jordan
Russell, Portions Copyright (C) 2000-2026 Martijn Laan (<https://jrsoftware.org>).
Its copyright notices in the setup program (e.g. its About box) are left in place,
as its license requires.

## FFmpeg

FFmpeg is **not bundled**, and no FFmpeg code or binary is distributed with this
project. It is the optional, advanced half of video export: the user points the app
at their own installation through the export dialog's "Locate FFmpeg" button (SAM also
uses an `ffmpeg` found on the `PATH`, such as the distribution's own package), and SAM
then runs that executable as a **subprocess** — it links no FFmpeg
code and shares no address space with it, so FFmpeg's licence attaches to the user's
own executable alone and never to this project.

At the user's request, SAM and its Windows installer can start the system's package
manager (`winget` on Windows, `pkexec` with `apt-get`, `dnf` or `pacman` on Linux) to
download FFmpeg. That copy goes from the package source to the user's machine and is not
distributed with SAM (the winget package, `Gyan.FFmpeg.Essentials`, is the gyan.dev
build, GPL-3.0). SAM still only runs it as a subprocess.

On Windows, MP4 export does not involve FFmpeg at all (see "Windows Media Foundation"
below), so a SAM install with no FFmpeg anywhere on the system still exports video.
The formats in the FFmpeg export dialog (wmv, MPEG-4 avi and gif) are FFmpeg's, and are
disabled until one is located. The separate "Export video as AVI file" entry is SAM's own
Motion-JPEG writer, which encodes frames with Qt's JPEG image plugin (covered by the Qt
section above) and involves no FFmpeg on any platform. On Linux there is no MP4 export,
so FFmpeg is needed for those other formats only.

Should a build ever be shipped alongside the application, it would have to be an
LGPL one (an `ffmpeg-*-lgpl` package: no `libx264`, `libx265` or other GPL-only
component) and the release would then also owe FFmpeg's licence text, that build's
exact version and `configure` line, and access to its corresponding sources from
the same place as the installer. None of that applies as things stand.

## Windows Media Foundation

On Windows only, MP4 (H.264) export uses the encoder built into Windows, through Media Foundation
(`mfplat`, `mfreadwrite` — see `mfvideo.cpp`). It is an operating-system component:
nothing is bundled, and the AVC patent licence covering it is the one that came
with the user's copy of Windows. The import libraries linked against it
(`libmfplat.a`, `libmfreadwrite.a`, `libmfuuid.a`) are part of the MinGW-w64
runtime covered above.
