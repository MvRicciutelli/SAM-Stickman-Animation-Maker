<p align="center">
  <img src="resources/samIcon.png" alt="SAM logo" width="160">
</p>

<h1 align="center">SAM - Stickman Animation Maker</h1>

<p align="center">
  Frame-by-frame stick figure animation for Windows and Linux.<br>
  Draw and rig a figure, pose it frame by frame, then export a video.
</p>

<p align="center">
  <a href="https://github.com/MvRicciutelli/SAM-Stickman-Animation-Maker/releases/latest/download/SAM-Setup.exe">
    <img src="https://img.shields.io/badge/Download%20SAM-for%20Windows-2ea44f?style=for-the-badge&logo=windows&logoColor=white" alt="Download SAM for Windows" height="48">
  </a>
  <a href="https://github.com/MvRicciutelli/SAM-Stickman-Animation-Maker/releases/latest/download/SAM-x86_64.AppImage">
    <img src="https://img.shields.io/badge/Download%20SAM-for%20Linux-2ea44f?style=for-the-badge&logo=linux&logoColor=white" alt="Download SAM for Linux" height="48">
  </a>
</p>

<p align="center">
  Free to use · source-available · Windows 10 and 11 (64-bit) · Linux (64-bit, AppImage) ·
  <a href="https://github.com/MvRicciutelli/SAM-Stickman-Animation-Maker/releases">all versions and what's new</a>
</p>

## How to install

### Windows

1. Click the green **Download SAM for Windows** button above. Your browser saves `SAM-Setup.exe`.
2. Open the downloaded file. You don't need administrator rights.
3. If Windows shows **"Windows protected your PC"**, click **More info**, then
   **Run anyway**. Windows shows this for any program that isn't code-signed by a paid
   certificate, not because something is wrong with it.
4. Follow the installer, then start SAM from the Start menu.

### Linux

1. Click the **Download SAM for Linux** button above. Your browser saves `SAM-x86_64.AppImage`.
2. Make it executable: `chmod +x SAM-x86_64.AppImage`.
3. Run it: `./SAM-x86_64.AppImage`.

The AppImage needs a `fusermount` or `fusermount3` program (package `fuse3` or `fuse`),
which most desktop distributions already have. It does not need `libfuse2`. Without FUSE,
start it with `./SAM-x86_64.AppImage --appimage-extract-and-run`. SAM runs on Wayland
through XWayland.

SAM checks for new versions when it starts and offers to open the download page when one
is out.

---

## Features

**Drawing**
- Eleven kinds of stick: line, rectangle, circle, taper, trapezoid, polygon, multi-line
  (with a width per vertex), image, freehand raster painting, text and vector shapes.
- Vector sticks hold pen-drawn shapes, several per stick, like layers. Each shape can have its
  own depth and mask.
- Freehand painting with layers and masks: brush, eraser, smudge, blur, burn, dodge, sponge,
  magnet and pixel selections.
- Any stick can be converted to any other kind in place.
- Fills and borders can be solid colours, linear or radial gradients, patterns (Photoshop
  `.pat` files or folders of PNG/JPG tiles) or your own images. An on-canvas handle lets you
  aim and scale a texture.
- Borders can be stamped with a brush tip instead of a pen. You can use Photoshop `.abr`
  brushes, import Krita `.bundle` brushes or save your own.
- Comes with free brush and pattern packs (all CC0, see [NOTICE.md](NOTICE.md) for credits).

**Rigging**
- Each figure is a tree of sticks: moving a stick carries its children with it.
- Inverse kinematics chains, a selectable master node, join/split of figures, horizontal
  and vertical flip.
- Morph vertices bend a freehand drawing when you pose them, with Circles or Bones weights.

**Animating**
- Frame-by-frame posing, with faded onion skins of as many previous frames as you choose.
- Generates inbetween frames between two keyframes.
- One layer per figure, plus per-stick depth ordering.
- Layer options: opacity, inner and outer shadow, glow, outline, colorize, blur and pixelate.
- Stick and layer variations: keep several versions (faces, hands, poses) and show one at a time.
- Copy and paste a single frame or a whole block of frames.
- Undo/redo, autosave and playback preview.
- Figure libraries: store figures once and drop them into any scene.

**Import and export**
- Imports and exports Pivot Animator `.stk` figures (Pivot 2 and Pivot 5) and Stick Nodes
  `.nodes` figures. Those formats have no gradients or textures, so exported fills become
  flat colours.
- Also imports (import only) the figures of a Pivot `.piv` animation and Stick Nodes `.nodemc`
  movie clips.
- Exports a PNG image sequence, and an AVI video (Motion-JPEG) out of the box on Windows and
  Linux. On Windows it also exports an MP4 video.
- With FFmpeg you also get WMV, animated GIF and MPEG-4 AVI (there is no MP4 export on Linux
  for now). SAM offers to install FFmpeg in one click, or you can point the export dialog at
  your own install.

**Workspace**
- Several animations open in tabs, with copy and paste between them.
- Dark, Light and Midtone colour schemes.
- Editable keyboard shortcuts (**File > Settings > Keyboard shortcuts**).
- Built-in user manual (**Help > User manual**, or F1).
- `samctl` command-line client: drives SAM from a terminal or a script, also without a window.

## Requirements

- Windows 10 or 11, 64-bit; or 64-bit x86 Linux with a glibc as recent as Ubuntu 22.04's.
- FFmpeg is optional and is never bundled. On Windows it is only needed for WMV, GIF and
  MPEG-4 AVI export. On Linux it is needed for the same three formats. SAM can install it for you
  in one click (`winget` on Windows, your package manager on Linux), and the Windows installer
  offers it as an option. You can also install it yourself, for example `sudo apt install ffmpeg`:
  SAM finds it on the `PATH`.

## Installing

On Windows, the installer (see [How to install](#how-to-install)) works for the current user only,
so it needs no administrator rights, and puts the program in `%LOCALAPPDATA%\Programs\SAM`.
On Linux there is nothing to install: the AppImage is a single file you can keep anywhere.

On first launch SAM creates its working folder in `Documents\SAM` (`~/Documents/SAM` on Linux):

| Folder              | Contents                                   |
|---------------------|--------------------------------------------|
| `myAnimations`      | your animations (`.sam`)                   |
| `myStickFigures`    | single saved figures (`.stck`)             |
| `Libraries`         | figure libraries (`.samlib`)               |
| `Brushes`           | brush tips (`.abr`, `.mbrush`)             |
| `myPatterns`        | pattern packs (`.pat`, folders of images)  |
| `myExportedVideos`  | default destination for video export       |

The bundled brushes, patterns and libraries are copied there too, without replacing files
you already have. On Linux this happens once per SAM version, at startup.
Uninstalling leaves this folder alone.

## File formats

| Extension | What it is                                                            |
|-----------|-----------------------------------------------------------------------|
| `.sam`    | a whole animation                                                     |
| `.samlib` | a library of figures                                                  |
| `.stck`   | one figure, native format                                             |
| `.stk`    | one figure, Pivot Animator (import/export)                            |
| `.nodes`  | one figure, Stick Nodes (import/export)                               |
| `.piv`    | the figures of a Pivot Animator animation (import only)               |
| `.nodemc` | a Stick Nodes movie clip (import only)                                |
| `.mbrush` | your own saved brush tips                                             |
| `.abr`    | Photoshop brushes (read only)                                         |
| `.pat`    | Photoshop patterns (read only)                                        |

`.mAnim` and `.marlib` files from MarionettaPlus, SAM's former name, open unchanged.

## Building from source

SAM is a qmake project. It is built with **Qt 6.6.1, MinGW 64-bit** (the kit Qt's
online installer calls *Desktop Qt 6.6.1 MinGW 64-bit*). On Linux use the **Desktop gcc 64-bit**
kit of the same Qt 6.6.1 (`~/Qt/6.6.1/gcc_64`).

**Qt Creator:** open `SAM.pro`, pick the MinGW 64-bit kit and build.

**Command line:** build in a folder next to the source checkout, not inside it:

```powershell
$env:PATH = "C:\Qt\6.6.1\mingw_64\bin;C:\Qt\Tools\mingw1120_64\bin;$env:PATH"
mkdir ..\build-SAM-Release; cd ..\build-SAM-Release
qmake ..\<checkout>\SAM.pro -spec win32-g++
mingw32-make -f Makefile.Release -j8
```

The program is `release\SAM.exe`. Run `windeployqt release\SAM.exe` to copy the Qt
runtime next to it if you want to run it outside Qt Creator.

### Installer

```powershell
powershell -ExecutionPolicy Bypass -File installer\build-installer.ps1
```

This builds Release, stages the program with its Qt and MinGW runtime and compiles
`installer\out\SAM-<version>-setup.exe` with [Inno Setup 6](https://jrsoftware.org/isinfo.php),
plus an identical `SAM-Setup.exe`. That fixed-name copy is the one to attach to a GitHub
release: the Download button above links to `releases/latest/download/SAM-Setup.exe`.
Add `-SkipInstaller` to stop after staging: `installer\out\app` is then a portable
folder. Anything placed in `installer\content\` (brushes, patterns, libraries,
figures) is copied into the user's `Documents\SAM` on install, without overwriting
files already there.

### AppImage (Linux)

```bash
bash installer/build-appimage.sh [--qt-dir ~/Qt/6.6.1/gcc_64] [--skip-appimage]
```

This is the Linux counterpart of the installer script. It builds Release, stages
`installer/out/AppDir` with `make install`, bundles Qt with linuxdeploy and writes
`installer/out/SAM-<version>-x86_64.AppImage`, plus an identical `SAM-x86_64.AppImage`
that is the one to attach to a GitHub release (the Linux Download button links to
`releases/latest/download/SAM-x86_64.AppImage`). It also writes
`SAM-x86_64-LGPL-sources.tar`, the source of the bundled LGPL-2.1 libraries, which goes on
the same release. `--skip-appimage` stops after staging, before the AppImage and the sources
archive. The packaging tools (linuxdeploy, its Qt plugin, appimagetool and the AppImage
runtime) are pinned releases checked by SHA-256, so the script needs network access to
download them. The sources archive needs `dpkg` and `apt` with `deb-src` entries (the CI
workflow adds them). Content in `installer/content/` is bundled the same way as on Windows.

The version number comes from `VERSION` in `SAM.pro`, and that is the only place to change
it: the window title, the About box, the update check and the installer all read it from there.

### Tests

`tests/tests.pro` is a QtTest suite covering the data model, undo/redo, file
formats and rendering:

```powershell
mkdir ..\build-tests; cd ..\build-tests
qmake ..\<checkout>\tests\tests.pro
mingw32-make -f Makefile.Release compiler_moc_source_make_all
mingw32-make -f Makefile.Release
$env:QT_QPA_PLATFORM = "offscreen"; .\release\tst_characterization.exe
```

Run the `compiler_moc_source_make_all` step whenever a test is added. Without it the
new test is silently left out. Under the `offscreen` platform no fonts are available,
so the text-rendering test is skipped. On Linux the steps are the same with `make` in place
of `mingw32-make` and `./release/tst_characterization` as the program.

Architecture and design notes are in [CLAUDE.md](CLAUDE.md), with deeper notes per area in
the [docs](docs) folder (`docs/ARCH_*.md`).

## License

Copyright (C) 2026 Matteo Vittorio Ricciutelli.

SAM is **source-available, not open source**. It is free to use for any purpose,
commercial included, under the [PolyForm Strict License 1.0.0](LICENSE) with the
additional permissions listed there. The animations, images and videos you make
with it are yours, including for commercial use.

Redistributing SAM or modifying it requires the author's written permission. To
request it, or to propose a contribution, write to matteoricciutelli(at)mail.com.
The full terms are in [LICENSE](LICENSE). It also lists the extra permissions that
apply to the Qt libraries.

SAM is built with [Qt](https://www.qt.io), dynamically linked under the LGPLv3.
Third-party notices, including the Qt and FFmpeg terms, are in [NOTICE.md](NOTICE.md)
and the [LICENSES](LICENSES) folder.
