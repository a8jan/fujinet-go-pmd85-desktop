#!/bin/sh
# Build and run the KDE frontend inside the KDE 6.11 SDK (flatpak), for
# development without Qt 6.7 or newer on the host (Ubuntu 24.04 has 6.4).
#
#   tools/dev-kde.sh sdl     # once: SDL3 into ~/.local/sdl3-kde611
#   tools/dev-kde.sh build   # configure (first time) + build build-kde/
#   tools/dev-kde.sh test    # the KDE and debugger tests, offscreen
#   tools/dev-kde.sh run     # run the app
#   tools/dev-kde.sh shell   # a shell in the SDK, same mounts
#   tools/dev-kde.sh install-desktop   # launcher entry + icons into
#                                      # ~/.local/share, starting `run`
#   tools/dev-kde.sh uninstall-desktop # remove them again, e.g. before
#                                      # trying the flatpak (same app id)
#
# Run from anywhere; paths resolve against the repository. The FujiNet
# library comes from the host build (tools/fujinet/work/out/), see README.
# GPMD85_SRC (env) points at a local GPMD85Emulator checkout; unset, CMake
# clones the pinned commit.
#
# SPDX-License-Identifier: GPL-3.0-or-later
set -eu

SDK=org.kde.Sdk//6.11
APP_ID=online.fujinet.go.pmd85.kde
SDL_TAG=release-3.4.12
SDL_PREFIX='$HOME/.local/sdl3-kde611'

REPO=$(cd "$(dirname "$0")/.." && pwd)

# The home mount is not optional: the app keeps its settings in
# ~/.config/fujinet-go-pmd85 and its ROMs and FujiNet tree in
# ~/.local/share/fujinet-go-pmd85. Without it they land in the sandbox's
# throwaway home and are gone when the app exits.
MOUNTS="--filesystem=home --filesystem=$REPO"
if [ -n "${GPMD85_SRC:-}" ]; then
    MOUNTS="$MOUNTS --filesystem=$GPMD85_SRC"
fi

sdk() {
    # shellcheck disable=SC2086
    flatpak run --user $MOUNTS "$@"
}

cmd=${1:-}
[ $# -gt 0 ] && shift
case "$cmd" in
sdl)
    sdk --share=network --command=sh "$SDK" -c "
        set -e
        src=\$HOME/.local/src/sdl3-kde611
        [ -d \"\$src\" ] || git clone --depth 1 --branch $SDL_TAG https://github.com/libsdl-org/SDL.git \"\$src\"
        cmake -S \"\$src\" -B \"\$src/build\" -G Ninja -DCMAKE_BUILD_TYPE=Release \
              -DSDL_TESTS=OFF -DSDL_TEST_LIBRARY=OFF -DCMAKE_INSTALL_PREFIX=$SDL_PREFIX
        cmake --build \"\$src/build\"
        cmake --install \"\$src/build\""
    ;;
build)
    gp=${GPMD85_SRC:+-DGPMD85_SRC=$GPMD85_SRC}
    # network for the first configure, which may clone the pinned GPMD85
    sdk --share=network --command=sh "$SDK" -c "
        set -e
        cd '$REPO'
        [ -f build-kde/build.ninja ] || cmake -S . -B build-kde -G Ninja \
              -DFRONTEND=kde -DWITH_FUJINET=OFF $gp \
              -DCMAKE_PREFIX_PATH=$SDL_PREFIX
        cmake --build build-kde"
    ;;
test)
    sdk --command=sh "$SDK" -c "
        cd '$REPO/build-kde' && QT_QPA_PLATFORM=offscreen ctest --output-on-failure -R '^(kde|debugger_kde)$'"
    ;;
run)
    sdk --socket=wayland --socket=fallback-x11 --share=ipc --share=network \
        --socket=pulseaudio --device=all --own-name="$APP_ID" \
        --cwd="$REPO" \
        --command="$REPO/build-kde/frontends/kde/fujinet-go-pmd85-kde" \
        "$SDK" "$@"
    ;;
shell)
    sdk --share=network --cwd="$REPO" --command=bash "$SDK"
    ;;
install-desktop)
    # Desktops (GNOME Shell, KDE, COSMIC) find a window's name and icon by
    # its app id in the installed launcher entries; a build-tree run has
    # none, hence a gear icon and the id's last word as the name. This
    # installs the entry (starting this script's `run`) and the icons.
    data=${XDG_DATA_HOME:-$HOME/.local/share}
    mkdir -p "$data/applications"
    sed "s|^Exec=.*|Exec=$REPO/tools/dev-kde.sh run|" \
        "$REPO/frontends/kde/data/$APP_ID.desktop" \
        > "$data/applications/$APP_ID.desktop"
    for d in "$REPO"/data/icons/hicolor/*/apps; do
        size=$(basename "$(dirname "$d")")
        mkdir -p "$data/icons/hicolor/$size/apps"
        cp "$d/fujinet-go-pmd85.png" "$data/icons/hicolor/$size/apps/$APP_ID.png"
    done
    command -v update-desktop-database >/dev/null &&
        update-desktop-database "$data/applications" || true
    command -v gtk-update-icon-cache >/dev/null &&
        gtk-update-icon-cache -f -q -t "$data/icons/hicolor" || true
    echo "installed $data/applications/$APP_ID.desktop and icons"
    ;;
uninstall-desktop)
    # The icon cache must be rebuilt, not just left: removing the PNGs
    # touches only the size folders, not hicolor/ itself, so GTK and the
    # Shell keep trusting a cache that names files no longer there, and an
    # installed flatpak of the same app id shows a blank icon. -f because
    # hicolor/'s own mtime has not changed.
    data=${XDG_DATA_HOME:-$HOME/.local/share}
    rm -f "$data/applications/$APP_ID.desktop" \
          "$data"/icons/hicolor/*/apps/"$APP_ID".png
    command -v update-desktop-database >/dev/null &&
        update-desktop-database "$data/applications" || true
    if [ -f "$data/icons/hicolor/icon-theme.cache" ]; then
        command -v gtk-update-icon-cache >/dev/null &&
            gtk-update-icon-cache -f -q -t "$data/icons/hicolor" || true
    fi
    echo "removed $data/applications/$APP_ID.desktop and icons"
    ;;
*)
    sed -n '2,19p' "$0" | sed 's/^# \{0,1\}//'
    exit 2
    ;;
esac
