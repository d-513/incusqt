#!/usr/bin/env bash
# Builds IncusQt-<version>-<arch>.AppImage.
#
# Meant for an old-ish glibc base (CI uses Ubuntu 22.04) so the result runs on most distros.
# Needs: Qt >= 6.5 with qmake on PATH (CI installs 6.8 LTS with aqtinstall), cmake, ninja,
# pkg-config, curl, unzip, libtool, and the dev packages for yaml-cpp and spice-client-glib.
# libvterm 0.3 is built from source when the system one is older.
set -euo pipefail

ROOT=$(cd "$(dirname "$0")/../.." && pwd)
WORK=${WORK:-$ROOT/build-appimage}
ARCH=$(uname -m)
VERSION=$(sed -n 's/^project(IncusQt VERSION \([0-9.]*\).*/\1/p' "$ROOT/CMakeLists.txt")
OUTPUT="IncusQt-$VERSION-$ARCH.AppImage"
INTER_VERSION=4.1
VTERM_VERSION=0.3.3

mkdir -p "$WORK"
cd "$WORK"
SUDO=$([ "$(id -u)" = 0 ] && echo "" || echo sudo)

if ! pkg-config --atleast-version=0.3 vterm; then
    echo "--- building libvterm $VTERM_VERSION"
    curl -fsSL "https://launchpad.net/libvterm/trunk/v0.3/+download/libvterm-$VTERM_VERSION.tar.gz" | tar xz
    make -C "libvterm-$VTERM_VERSION" PREFIX=/usr/local -j"$(nproc)"
    $SUDO make -C "libvterm-$VTERM_VERSION" PREFIX=/usr/local install
    $SUDO ldconfig
fi

echo "--- building IncusQt $VERSION"
rm -rf AppDir build
cmake -S "$ROOT" -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX=/usr \
    -DCMAKE_PREFIX_PATH="$(qmake -query QT_INSTALL_PREFIX)" -DINCUSQT_FONT_DIR=
cmake --build build
DESTDIR="$WORK/AppDir" cmake --install build

echo "--- bundling Inter"
curl -fsSL -o inter.zip "https://github.com/rsms/inter/releases/download/v$INTER_VERSION/Inter-$INTER_VERSION.zip"
mkdir -p AppDir/usr/share/incusqt/fonts AppDir/usr/share/licenses/inter
unzip -o -j inter.zip Inter.ttc -d AppDir/usr/share/incusqt/fonts
unzip -o -j inter.zip LICENSE.txt -d AppDir/usr/share/licenses/inter
install -Dm644 "$ROOT/LICENSE" AppDir/usr/share/licenses/incusqt/LICENSE

echo "--- fetching linuxdeploy"
for tool in linuxdeploy/releases/download/continuous/linuxdeploy-$ARCH.AppImage \
            linuxdeploy-plugin-qt/releases/download/continuous/linuxdeploy-plugin-qt-$ARCH.AppImage; do
    [ -x "$(basename "$tool")" ] || { curl -fsSL -o "$(basename "$tool")" "https://github.com/linuxdeploy/$tool"; chmod +x "$(basename "$tool")"; }
done

# Wayland as well as X11. The Wayland client plugins are copied in by hand and linuxdeploy
# pulls in their libraries (--deploy-deps-only).
QT_PLUGINS=$(qmake -query QT_INSTALL_PLUGINS)
mkdir -p AppDir/usr/plugins/platforms
cp -a "$QT_PLUGINS"/platforms/libqwayland*.so AppDir/usr/plugins/platforms/
extra=()
for dir in wayland-shell-integration wayland-decoration-client wayland-graphics-integration-client; do
    if [ -d "$QT_PLUGINS/$dir" ]; then
        cp -a "$QT_PLUGINS/$dir" AppDir/usr/plugins/
        extra+=(--deploy-deps-only "AppDir/usr/plugins/$dir")
    fi
done

# The admin helper stays as built: the app copies it out of the image before pkexec runs it
# (see AdminBridge::helperPath), so it must not depend on libraries inside the AppImage.
echo "--- creating $OUTPUT"
export APPIMAGE_EXTRACT_AND_RUN=1 # no FUSE needed (CI containers)
export QMAKE=qmake
export EXTRA_QT_PLUGINS="svg"
export EXTRA_PLATFORM_PLUGINS="libqwayland-generic.so;libqwayland-egl.so"
export LDAI_OUTPUT="$OUTPUT"
export LDAI_UPDATE_INFORMATION="gh-releases-zsync|d-513|incusqt|latest|IncusQt-*-$ARCH.AppImage.zsync"
./linuxdeploy-"$ARCH".AppImage --appdir AppDir \
    --executable AppDir/usr/bin/incusqt \
    --desktop-file AppDir/usr/share/applications/incusqt.desktop \
    --icon-file AppDir/usr/share/icons/hicolor/scalable/apps/incusqt.svg \
    --deploy-deps-only AppDir/usr/plugins/platforms \
    "${extra[@]}" \
    --plugin qt --output appimage

echo "--- done: $WORK/$OUTPUT"
