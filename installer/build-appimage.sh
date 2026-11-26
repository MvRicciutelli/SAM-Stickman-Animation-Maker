#!/usr/bin/env bash
# Builds SAM - Stickman Animation Maker in Release and packages it as an AppImage:
#   installer/out/SAM-<version>-x86_64.AppImage, plus SAM-x86_64.AppImage and
#   SAM-x86_64-LGPL-sources.tar (the two release assets).
#
# The Linux counterpart of build-installer.ps1. The AppDir layout comes from SAM.pro's install
# rules (make install); linuxdeploy and its Qt plugin bundle the Qt runtime, appimagetool packs
# it with the pinned AppImage runtime. Needs dpkg/apt (Ubuntu) and deb-src entries. The bundled content
# (installer/content) lands in usr/share/sam/content, and the app seeds it into ~/Documents/SAM
# at startup (SeedBundledContent()). FFmpeg is NOT bundled (see NOTICE.md).
#
# Version comes from VERSION in SAM.pro.
#
# Usage:
#   bash installer/build-appimage.sh [--qt-dir ~/Qt/6.6.1/gcc_64] [--skip-appimage]
# --skip-appimage stops after the AppDir is staged and checked (installer/out/AppDir).
set -euo pipefail

qt_dir="${QT_DIR:-$HOME/Qt/6.6.1/gcc_64}"
skip_appimage=0
while [ $# -gt 0 ]; do
    case "$1" in
        --qt-dir) qt_dir="$2"; shift 2 ;;
        --skip-appimage) skip_appimage=1; shift ;;
        *) echo "Unknown option: $1" >&2; exit 2 ;;
    esac
done

here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
root="$(dirname "$here")"
build="$(dirname "$root")/build-SAM-appimage"
out="$here/out"
appdir="$out/AppDir"
tools="$out/tools"

fail() { echo "$*" >&2; exit 1; }

# fail fast, not after a build of minutes
qmake="$qt_dir/bin/qmake"
[ -x "$qmake" ] || fail "Not found: $qmake (pass --qt-dir)"
# Qt-third-party-notices.txt lists what is inside THIS Qt build, and kritabundle.cpp uses
# Qt-private API: another Qt version needs both re-checked (same rule as build-installer.ps1)
qt_version="$("$qmake" -query QT_VERSION)"
[ "$qt_version" = "6.6.1" ] || fail "Qt $qt_version is not 6.6.1: regenerate LICENSES/Qt-third-party-notices.txt for it and update NOTICE.md first."
# The notices the shipped components' licenses require to travel with the binaries (NOTICE.md).
# A missing one is a license violation, not a cosmetic gap: stop instead of shipping without it.
notices=(LICENSE NOTICE.md LICENSES/LGPLv3.txt LICENSES/GPLv3.txt LICENSES/Qt-third-party-notices.txt
         LICENSES/LGPLv2.1.txt LICENSES/Linux-bundled-libraries.txt
         "installer/content/Brushes/Bundled brushes - credits and licenses.txt"
         "installer/content/myPatterns/Kenney Pattern Pack/License.txt"
         "installer/content/myPatterns/n4 Seamless Pattern Pack/License.txt")
for f in "${notices[@]}"; do
    [ -f "$root/$f" ] || fail "Missing license notice: $f (see NOTICE.md)"
done

version="$(sed -n 's/^[[:space:]]*VERSION[[:space:]]*=[[:space:]]*\([^[:space:]]*\).*/\1/p' "$root/SAM.pro" | head -n 1)"
echo "== SAM - Stickman Animation Maker $version"

echo "== Building (Release) in $build"
mkdir -p "$build"
(cd "$build" && "$qmake" "$root/SAM.pro" CONFIG+=release PREFIX=/usr && make -j"$(nproc)")
# samctl: the command-line client (docs/ARCH_CLI.md), installed next to SAM in usr/bin
mkdir -p "$build/samctl"
(cd "$build/samctl" && "$qmake" "$root/tools/samctl/samctl.pro" CONFIG+=release PREFIX=/usr && make -j"$(nproc)")

echo "== Staging $appdir"
rm -rf "$appdir"
make -C "$build" install INSTALL_ROOT="$appdir"
make -C "$build/samctl" install INSTALL_ROOT="$appdir"

# Pinned tool releases, checked by SHA-256: a moving "continuous" build changes what gets bundled
# (and so which notices are owed) without anyone noticing. Bumping one means updating its hash
# AND re-checking installer/linux/bundled-libs-covered and the runtime rows of NOTICE.md.
# The runtime is the only part of them that ships inside the AppImage.
fuse_tarball=https://github.com/libfuse/libfuse/releases/download/fuse-3.15.0/fuse-3.15.0.tar.xz
fuse_sha256=70589cfd5e1cff7ccd6ac91c86c01be340b227285c5e200baa284e401eea2ca0
runtime_tag=20251108
pins=(
    "linuxdeploy-x86_64.AppImage https://github.com/linuxdeploy/linuxdeploy/releases/download/1-alpha-20251107-1/linuxdeploy-x86_64.AppImage c20cd71e3a4e3b80c3483cef793cda3f4e990aca14014d23c544ca3ce1270b4d"
    "linuxdeploy-plugin-qt-x86_64.AppImage https://github.com/linuxdeploy/linuxdeploy-plugin-qt/releases/download/1-alpha-20250213-1/linuxdeploy-plugin-qt-x86_64.AppImage 15106be885c1c48a021198e7e1e9a48ce9d02a86dd0a1848f00bdbf3c1c92724"
    "appimagetool-x86_64.AppImage https://github.com/AppImage/appimagetool/releases/download/1.9.1/appimagetool-x86_64.AppImage ed4ce84f0d9caff66f50bcca6ff6f35aae54ce8135408b3fa33abfc3cb384eb0"
    "runtime-x86_64 https://github.com/AppImage/type2-runtime/releases/download/$runtime_tag/runtime-x86_64 2fca8b443c92510f1483a883f60061ad09b46b978b2631c807cd873a47ec260d"
)
# linuxdeploy finds its plugins next to itself
mkdir -p "$tools"
for pin in "${pins[@]}"; do
    read -r name url sha <<< "$pin"
    file="$tools/$name"
    [ -f "$file" ] || curl -fsSL -o "$file" "$url"
    echo "$sha  $file" | sha256sum -c --quiet - || { rm -f "$file"; fail "$name does not match its pinned SHA-256"; }
    chmod +x "$file"
done
# extract-and-run, because CI containers and WSL have no FUSE to mount an AppImage with
export APPIMAGE_EXTRACT_AND_RUN=1
export QMAKE="$qmake"
linuxdeploy="$tools/linuxdeploy-x86_64.AppImage"

echo "== Bundling the Qt runtime"
# offscreen: the platform of `SAM --headless`, which samctl starts (no display needed).
# The custom AppRun sends `SAM-x86_64.AppImage samctl ...` to samctl (installer/linux/AppRun);
# copied first because a Windows checkout loses its executable bit.
install -m 755 "$here/linux/AppRun" "$tools/AppRun"
EXTRA_PLATFORM_PLUGINS=libqoffscreen.so "$linuxdeploy" --appdir "$appdir" \
    --executable "$appdir/usr/bin/samctl" --custom-apprun "$tools/AppRun" --plugin qt

# every shared object now in usr/lib and usr/plugins must be covered by a notice
# (installer/linux/bundled-libs-covered); the LGPL-2.1 ones also owe their source
covered="$here/linux/bundled-libs-covered"
uncovered=()
needs_source=()
shopt -s nullglob
for lib in "$appdir"/usr/lib/*.so* "$appdir"/usr/plugins/*/*.so; do
    rel="${lib#"$appdir"/usr/}"
    found=0
    while read -r pattern notice flag; do
        if [ -z "$pattern" ] || [ "${pattern:0:1}" = "#" ]; then
            continue
        fi
        # shellcheck disable=SC2053 # $pattern is a glob on purpose
        if [[ "$rel" == $pattern ]]; then
            [ -f "$root/$notice" ] || fail "$covered covers $pattern with $notice, which is missing"
            [ "$flag" = source ] && needs_source+=("$(basename "$lib")")
            found=1
            break
        fi
    done < "$covered"
    [ "$found" = 1 ] || uncovered+=("$rel")
done
if [ ${#uncovered[@]} -gt 0 ]; then
    printf '  %s\n' "${uncovered[@]}" >&2
    fail "These bundled files have no license notice: add each to LICENSES/, NOTICE.md and $covered."
fi

if [ "$skip_appimage" = 1 ]; then
    echo "== AppDir ready: $appdir"
    exit 0
fi

# LGPL-2.1 section 4: the source of an LGPL-2.1 library distributed as a binary must be offered
# from the same place. The libraries are Ubuntu's, unmodified: their Ubuntu source packages are
# the corresponding source. The runtime statically links a patched libfuse 3.15.0: its source
# is the libfuse release plus the runtime's own source tree (which holds the patch).
# apt-get source needs deb-src entries in the APT sources (the CI workflow adds them).
echo "== Collecting the LGPL-2.1 sources"
sources="$out/lgpl-sources"
rm -rf "$sources"
mkdir -p "$sources"
declare -A fetched=()
for name in "${needs_source[@]}"; do
    pkg="$( (dpkg -S "*/x86_64-linux-gnu/$name" || true) | head -n 1 | cut -d: -f1)"
    [ -n "$pkg" ] || fail "No Ubuntu package owns $name: cannot collect its source"
    src="$(dpkg-query -W -f='${source:Package}=${source:Version}' "$pkg")"
    [ -n "${fetched[$src]:-}" ] && continue
    fetched[$src]=1
    (cd "$sources" && apt-get source --download-only "$src") || fail "apt-get source $src failed: enable deb-src in the APT sources"
done
curl -fsSL -o "$sources/fuse-3.15.0.tar.xz" "$fuse_tarball"
echo "$fuse_sha256  $sources/fuse-3.15.0.tar.xz" | sha256sum -c --quiet - || fail "fuse-3.15.0.tar.xz does not match its pinned SHA-256"
curl -fsSL -o "$sources/type2-runtime-$runtime_tag.tar.gz" "https://github.com/AppImage/type2-runtime/archive/refs/tags/$runtime_tag.tar.gz"
tar -cf "$out/SAM-x86_64-LGPL-sources.tar" -C "$sources" .

echo "== Packaging the AppImage"
# appimagetool with the pinned runtime, instead of linuxdeploy --output appimage, which would
# fetch whatever runtime is current
ARCH=x86_64 "$tools/appimagetool-x86_64.AppImage" --runtime-file "$tools/runtime-x86_64" \
    "$appdir" "$out/SAM-$version-x86_64.AppImage"
# the assets to attach to the GitHub release: fixed names, so a download link to
# releases/latest/download/SAM-x86_64.AppImage keeps working across versions
cp "$out/SAM-$version-x86_64.AppImage" "$out/SAM-x86_64.AppImage"
echo "== Done: $out/SAM-$version-x86_64.AppImage"
echo "   release assets: $out/SAM-x86_64.AppImage and $out/SAM-x86_64-LGPL-sources.tar"
