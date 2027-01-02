## Release installer

`installer/build-installer.ps1` builds Release in a sibling `build-SAM-installer`,
stages `installer/out/app` (exe + `windeployqt` + LICENSE/NOTICE/LICENSES; `-SkipInstaller`
stops there, a portable folder) and compiles `installer/SAM.iss` with Inno Setup 6.
Version = `VERSION` in the `.pro`, the one source of truth. qmake writes it into `version.h`
in the build directory (`QMAKE_SUBSTITUTES`, template `src/version.h.in`) as `APP_VERSION`,
which the window title, the About box and the update check read. Keep it a generated header,
never a `-D` define: make does not track compiler flags, so after a bump a define left
`updatecheck.o` on the old version and the app offered an update to the version it already
was. The template is parsed as qmake syntax: quotes stay escaped, and no apostrophes.

**Update check** (`updatecheck.h/.cpp`, called from `MyMainWindow`'s constructor): asks
GitHub's `releases/latest` in the background, and if its tag is newer (`IsNewerRelease()`:
numeric, optional `v`, trailing zeros ignored) offers to open the release page in the browser.
No download, no self-install, on purpose. Silent on every failure. **The releases must be
public**: the app has no GitHub login, and a token in the exe is what got the previous update
check removed (`version.exe` shipped MySQL credentials). While the repo is private GitHub answers
404 and the check never prompts. So a release is: bump `VERSION`, build the installer, publish a
GitHub release tagged `v<VERSION>` with the installer attached **as `SAM-Setup.exe`** (the
fixed-name copy `build-installer.ps1` writes next to the versioned one): README's Download button
links to `releases/latest/download/SAM-Setup.exe`, so any other asset name breaks it. The install is **per-user on purpose** (`PrivilegesRequired=lowest`): `{userdocs}`
is the installing user's own Documents folder (where the bundled content is seeded), and no admin rights are needed.
`SAM.iss` has an `[InstallDelete]` entry that removes a leftover `{app}\image2Avi.exe` (the old AVI helper) on upgrade.
Bundled content is whatever sits in `installer/content/`, seeded into
`Documents\SAM\` with `onlyifdoesntexist` — a user's existing `defaultLib.samlib`
is never replaced, so new stock figures for existing users belong in a separately named
`.samlib`. FFmpeg is never bundled.

**The license is accepted once, on the installer's license page** (`LicenseFile=` in
`SAM.iss`). The app has no first-run prompt any more, and Help ▸ Terms and Conditions shows
the compiled-in LICENSE read-only (the "SAM license" tab of the notices dialog). Use is
allowed for any purpose, commercial included: that is additional permission 1 in LICENSE,
layered on PolyForm Strict, whose own text stays verbatim. Keep the README, NOTICE.md and
the About box summaries in step with it.

**Bundled brushes and patterns are third-party CC0 packs, and they stay outside SAM's license.**
The packs are Kenney Pattern Pack, n4's Seamless Pattern Pack, Popple (`.abr`), David Revoy
2023-01, Nylnook v1.1 and v2 Generic Pen. The last three are `.mbrush` files that the app's own
`ImportKritaBundle()` produced from the original bundles. LICENSE's preamble, NOTICE.md and the
credits files next to the packs all say that SAM's license does not cover them. Two licensing
facts drive the choices:
- Some Revoy/Nylnook tips are byte-identical to Krita's default tips, which Krita's data README
  puts under CC BY 3.0. They are credited that way, and CC BY forbids adding restrictions, which
  is exactly why the packs must not fall under PolyForm.
- Nylnook's "Airbrush" was deleted from the bundled v1.1 because its `cazu-spray.gbr` is Pablo
  Cazorla's, with no verifiable license.

Add a pack only with its license verified, and with a row in NOTICE.md plus a license file
beside it.

**Qt's LGPL does not cover the code Qt bundles.** zlib, libpng, FreeType, HarfBuzz, PCRE2,
libjpeg-turbo and the rest keep their authors' licenses, and most of those require a notice
with every binary copy. That is why `LICENSES/Qt-third-party-notices.txt` exists: it was
generated from `C:\Qt\Docs\Qt-6.6.1\qt*\*-attribution-*.html`. NOTICE.md's "Third-party code
inside the Qt libraries" section carries the sentences FreeType's FTL and the IJG license want
in the documentation, a license → component table, and the MPL-2.0 source pointer for the Public
Suffix List inside `Qt6Network`. `libwinpthread` is MIT/BSD, not under the GCC exception, so its
COPYING ships too.

These notices ship in three places:
- **The app:** NOTICE.md, LICENSE and every `LICENSES/*.txt` are compiled in (`myres.qrc`).
  Help ▸ Third-party notices shows them, one tab per text, and a NOTICE.md link to a file
  switches to its tab.
- **The install folder:** `build-installer.ps1` copies LICENSE, NOTICE.md and `LICENSES\` next
  to the exe. It **refuses to build** if any required notice file is missing, or if `-QtDir` is
  not 6.6.1, since the notices file and kritabundle's private-API use are both tied to that
  build. On a Qt upgrade, regenerate the notices and update the table.
- **The documents folder:** `SAM.iss` installs content `*.txt` (credits and license files) with
  plain `ignoreversion` rather than `onlyifdoesntexist`, so they always describe the packs as
  shipped.

## Linux build and AppImage

A release is now: bump `VERSION`, build both packages, publish the GitHub release with
`SAM-Setup.exe`, `SAM-x86_64.AppImage` and `SAM-x86_64-LGPL-sources.tar` attached.

**Build script.** `bash installer/build-appimage.sh [--qt-dir ~/Qt/6.6.1/gcc_64] [--skip-appimage]`
is the counterpart of `build-installer.ps1`. It builds Release in a sibling `build-SAM-appimage`,
stages `installer/out/AppDir` with `make install`, downloads the packaging tools into
`installer/out/tools`, bundles Qt with linuxdeploy and linuxdeploy-plugin-qt, packs the AppDir with
appimagetool (`--runtime-file`, not `linuxdeploy --output appimage`) and writes
`installer/out/SAM-<version>-x86_64.AppImage` plus the fixed-name copy `SAM-x86_64.AppImage`.
**The fixed name is the release asset name**: README's Linux button links to
`releases/latest/download/SAM-x86_64.AppImage`, so any other name breaks it. The tools are pinned
releases checked by SHA-256, no "continuous" builds: linuxdeploy 1-alpha-20251107-1,
linuxdeploy-plugin-qt 1-alpha-20250213-1, appimagetool 1.9.1 and type2-runtime 20251108. All are
build tools except the runtime, which ships inside the AppImage (a separate program at the start of
the file, not linked into SAM; NOTICE.md has its rows). Same refusals as the Windows script: Qt must
be 6.6.1 (`qmake -query QT_VERSION`), and the required notice files must exist.
`.gitattributes` forces LF for `*.sh` and `installer/linux/*`.

**Gate.** Every file linuxdeploy puts in `AppDir/usr/lib` and `AppDir/usr/plugins` must match a line
of `installer/linux/bundled-libs-covered`, format `<path glob relative to AppDir/usr> <notice file>
[source]`; otherwise the script lists the strays and refuses. The list names every allowed file
explicitly, with no `libQt6*` wildcard: some Qt add-ons (Virtual Keyboard, Charts, ...) are GPL-only
and a wildcard would let them through. A bundled GPL-only component therefore cannot reach a release
unnoticed. A `source` marker means an LGPL-2.1 library whose Ubuntu source package goes into the
sources archive (next paragraph).

**LGPL-2.1 source archive.** LGPL-2.1 §4 requires the source to be offered from the same place as
the binary, so the script also writes `SAM-x86_64-LGPL-sources.tar`, attached to the same release:
the Ubuntu source packages (`apt-get source`) of every `source` library (GLib, libsystemd, Libgcrypt,
keyutils), plus `fuse-3.15.0.tar.xz` and the type2-runtime 20251108 source tree, which holds the
libfuse patch (`mount.c`). It needs `dpkg`/`apt` and `deb-src` entries (the CI workflow adds them);
`--skip-appimage` stops before it. Qt's source stays on download.qt.io. LICENSE §3 (relink, replace,
reverse engineer) covers these LGPL-2.1 libraries as well as Qt. In an AppImage a user relinks with
`./SAM-x86_64.AppImage --appimage-extract`, replaces the libraries under `squashfs-root/usr/lib` and
starts `squashfs-root/AppRun`.

**Bumping a tool.** Update its SHA-256 in `build-appimage.sh`, then re-check
`installer/linux/bundled-libs-covered` and the runtime rows in NOTICE.md: a new linuxdeploy, plugin or
runtime can change the bundled set.

**The bundled set is measured.** It started from an analysis of the Qt 6.6.1 gcc_64 binaries'
dependencies against the AppImage excludelist and the Ubuntu 22.04 packages. The first CI run that
reached the gate (December 2026) found seven libraries the analysis missed: libXau, libXdmcp, libbsd,
libmd, libbrotlicommon, libbrotlidec and libpng16, all permissive. Their texts are the jammy package
copyright files, verbatim (libpng's GPL-2+ entries cover only `contrib/` and the Debian packaging, not
the library). Any later difference fails the gate the same way, and the fix is a notice and an allowlist
line (plus a `source` marker if the library is LGPL-2.1). A test checks that every `LICENSES/*.txt` is in exactly one qrc and linked from NOTICE.md,
and that every notice named in `bundled-libs-covered` exists.

**Install layout.** `SAM.pro` has a `unix:!macx:!android` block (`make install INSTALL_ROOT=<dir>`,
`PREFIX` default `/usr`): `bin/SAM`, `share/applications/sam.desktop`,
`share/icons/hicolor/256x256/apps/sam.png`, `share/sam/content` (= `installer/content`) and
`share/doc/sam` (LICENSE, NOTICE.md, `LICENSES/`).

**Bundled content.** A package cannot write into the user's home at install time, so on
non-Windows builds `Widget::CreatePaths()` calls `SeedBundledContent()` (`contentseed.h/.cpp`) at
startup. It copies `<prefix>/share/sam/content` into `~/Documents/SAM` (`DocumentsLocation`) with
`SAM.iss`'s rules: never replaces a file the user already has, except `*.txt` credits and license
files, which are always refreshed; skips `.gitkeep`; makes copies owner-writable. It runs once per
app version (marker `Documents/SAM/.content-version`), so a deleted pack stays deleted until the
next upgrade, like a reinstall on Windows. Pinned by `BundledContentSeedsLikeTheWindowsInstaller`.

**Windows-only code.** Behind `#ifdef Q_OS_WIN` and `win32:` in `SAM.pro`: the "Export video as MP4
file" entry plus the export dialog's MP4 option (Media Foundation, `src/mfvideo.cpp`). Linux has no
mp4 export for now. The AVI entry is not Windows-only (see "AVI export").

**AVI export.** File > "Export video as AVI file" (Windows and Linux) is SAM's own Motion-JPEG
writer, `MjpegAviWriter` (`src/avimjpeg.h/.cpp`: `Open`/`AddFrame`/`Close`). Each frame is a JPEG
keyframe chunk encoded by Qt's JPEG image plugin; `Close` writes the `idx1` index and patches the
sizes. `ImageExport` in `AVI` mode renders each frame and writes it straight into the `.avi` on the
render thread: no PNG scratch files, no render folder. A failed video is deleted and the error is
shown. A modal dialog (`aviExportDialog`) comes before the save-file dialog: frames per second
(1-120, default the animation's FPS), JPEG quality (1-100, default 90), size in % (10-400, default
100, with the resulting pixel size shown) and a first/last frame range (default all). It needs
nothing beyond Qt's JPEG plugin (`imageformats/qjpeg.dll`, `libqjpeg.so`, both already shipped
and covered by NOTICE.md's Qt section). AVI 1.0 caps a file at 4 GB: past that the export fails with
a message (upgrade path: OpenDML). Files are larger than H.264, and browsers do not play AVI.
No FFmpeg is involved, so Linux has video export out of the box.

**FFmpeg (wmv, gif, MPEG-4 avi).** The AVI entry above needs no FFmpeg. File > "Export video using
FFMPEG" offers wmv, avi (MPEG-4, the default on Linux) and gif through the user's own ffmpeg, so
FFmpeg is needed for those formats only. `ResolveFfmpeg()` uses the remembered path, else an
`ffmpeg` found on `PATH` on both platforms, so a distro ffmpeg (`sudo apt install ffmpeg`) is
picked up automatically. On Windows it also reads the user and system `PATH` fresh from the
registry, so an FFmpeg installed while SAM runs is found without a restart. "Locate FFmpeg..."
accepts a file named `ffmpeg` (Windows: `ffmpeg.exe`). Without ffmpeg the dialog's formats and
file picker are disabled, and the dialog's button reads "Install FFmpeg..." (it opens the prompt
below); once one is found it reads "Locate FFmpeg...". FFmpeg is still never bundled.
At startup outside Windows, a remembered path that no longer exists is replaced by the `PATH`
ffmpeg and saved to `config.json`. If there is none on the first run (no `config.json` yet),
`PromptForFfmpeg()` asks the user to install one or locate it. Later runs stay quiet. The same
prompt runs before the export dialog opens on Linux, on Export when ffmpeg has gone missing, and
from the dialog's button on Windows; the dialog opens only once an ffmpeg exists.

**Export progress.** The ffmpeg and mp4 exports show `exportProgressDialog`, a non-modal
`QProgressDialog` (the user may keep editing). Its range is two steps per frame: the first half is
rendering (`ImageExport::ExportProgress`), the second encoding. ffmpeg's half comes from the `frame=N`
lines of `-progress pipe:1`, parsed in `MyMainWindow::ImageRenderOver()`; the mp4 half from
`WriteMp4WithMediaFoundation()`'s `frame_done` callback. Closing the dialog hides the progress, it does
not cancel the export. The direct AVI and image sequence exports have no dialog.

The prompt has an "Install FFmpeg" button when `FfmpegInstallCommand()` returns a command, and
`InstallFfmpeg()` runs it behind a busy dialog. Windows: `winget install --exact --id
Gyan.FFmpeg.Essentials --source winget --accept-source-agreements --accept-package-agreements
--disable-interactivity`, hidden (a portable package for the current user, no admin rights).
Linux: `pkexec` plus the first package manager found: `apt-get install -y ffmpeg`,
`dnf install -y ffmpeg-free` or `pacman -S --needed --noconfirm ffmpeg`; the desktop asks for
the password. openSUSE (FFmpeg only in Packman) and systems without `pkexec` get no command, and
the prompt shows the install hint instead of the button. Windows without winget gets "Open
download page" instead. A failed install shows the end of the command's output. The prompt then
comes back until ffmpeg is found or the user closes it. The package manager downloads the user's
own copy (the winget package is the gyan.dev build, GPL-3.0); SAM only runs it as a subprocess.
The Windows installer has the same option: task `OfferFfmpegInstall` in `installer/SAM.iss`,
checked by default, shown only when winget exists, no `ffmpeg.exe` is on `PATH` and
`{userdocs}\SAM\config.json` does not mention an `ffmpeg.exe`. A `[Run]` entry runs the same winget
command hidden. The installer does not report a failure: SAM offers the install again.

**CI.** `.github/workflows/linux.yml` (push, PR, manual) runs on `ubuntu-22.04`, the oldest glibc
baseline on purpose. It installs Qt 6.6.1 with `jurplel/install-qt-action`, runs the
characterization tests with `QT_QPA_PLATFORM=offscreen`, builds the AppImage and uploads
`SAM-x86_64.AppImage` and `SAM-x86_64-LGPL-sources.tar` as one artifact (it adds deb-src
entries for the sources step). The Windows build and installer stay manual.

**In-app notices per platform.** Each build compiles in only the license texts of what it ships:
the MinGW, winpthreads and GCC-runtime texts in `resources/windows.qrc`,
`Linux-bundled-libraries.txt` and `LGPLv2.1.txt` in `resources/linux.qrc` (everything common
stays in `myres.qrc`), and `MyMainWindow::ShowNotices()` shows the matching tabs. NOTICE.md stays
one file for both. `EveryLicenseTextIsCompiledInAndLinked` pins it.

**Not done.**
- The update check works unchanged on Linux: it opens the GitHub release page.
- No file associations or MIME types on either platform (the app does not open a file passed on
  the command line), and no AppStream metainfo yet.
- Only the xcb platform plugin is bundled, so Wayland sessions run through XWayland.

