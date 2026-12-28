#!/bin/sh
# Cross-build the Windows app with MinGW-w64 on Linux and run it (and the
# tests) under Wine -- what .github/workflows/windows.yml does on CI.
#
#   tools/dev-windows.sh deps    # once: the static libraries (zlib, expat,
#                                # MbedTLS, OpenSSL, SDL3) into
#                                # ~/.local/mingw-pmd85
#   tools/dev-windows.sh build   # configure (first time) + build build-win/,
#                                # the FujiNet runtime (fujinet.dll) included
#   tools/dev-windows.sh test    # ctest under Wine
#   tools/dev-windows.sh run     # the app under Wine
#   tools/dev-windows.sh package # the portable folder, build-win/portable/
#   tools/dev-windows.sh dpi 144 # Wine's dpi in that prefix (96 = 100 %,
#                                # 144 = 150 %, 192 = 200 %): Wine does not
#                                # follow the desktop's scale by itself
#   tools/dev-windows.sh vm-test [regex]  # the tests on a real Windows
#                                # machine over SSH (tools/windows-vm-test.py:
#                                # PMD85_WIN_VM=user@host, PMD85_WIN_VM_KEY)
#
# Needs the mingw-w64 packages (the posix thread model: x86_64-w64-mingw32-
# gcc-posix), Wine, cmake, perl, git and curl. Wine runs in a prefix of its
# own, ~/.local/share/wine-pmd85, so a ~/.wine is left alone.
# GPMD85_SRC (env) points at a local GPMD85Emulator checkout; unset, CMake
# clones the pinned commit.
#
# SPDX-License-Identifier: GPL-3.0-or-later
set -eu

REPO=$(cd "$(dirname "$0")/.." && pwd)
DEPS=${PMD85_MINGW_PREFIX:-$HOME/.local/mingw-pmd85}
BUILD=$REPO/build-win
export WINEPREFIX=${WINEPREFIX:-$HOME/.local/share/wine-pmd85}
export WINEDEBUG=${WINEDEBUG:--all}
EXE=$BUILD/frontends/windows/fujinet-go-pmd85-windows.exe

cmd=${1:-}
[ $# -gt 0 ] && shift
case "$cmd" in
deps)
    "$REPO/.github/workflows/mingw-deps.sh" "$DEPS"
    ;;
build)
    [ -f "$DEPS/toolchain.cmake" ] || { echo "no $DEPS/toolchain.cmake: run '$0 deps' first" >&2; exit 1; }
    # The FujiNet runtime's own build takes its toolchain from
    # FUJINET_CMAKE_ARGS (word-split: no spaces inside a value), as on CI.
    export MBEDTLS_ROOT_DIR="$DEPS"
    export CPATH="$DEPS/include"
    export FUJINET_CMAKE_ARGS="-DCMAKE_TOOLCHAIN_FILE=$DEPS/toolchain.cmake -DCMAKE_PREFIX_PATH=$DEPS -DCMAKE_CROSSCOMPILING_EMULATOR=wine -DCMAKE_C_FLAGS=-Wno-error=stringop-truncation -DCMAKE_CXX_FLAGS=-Wno-error=conversion-null"
    if [ ! -f "$BUILD/CMakeCache.txt" ]; then
        gen=
        command -v ninja >/dev/null && gen="-G Ninja"
        # shellcheck disable=SC2086
        cmake -S "$REPO" -B "$BUILD" $gen \
            -DCMAKE_TOOLCHAIN_FILE="$DEPS/toolchain.cmake" \
            -DCMAKE_PREFIX_PATH="$DEPS" \
            -DCMAKE_CROSSCOMPILING_EMULATOR=wine \
            ${GPMD85_SRC:+-DGPMD85_SRC=$GPMD85_SRC}
    fi
    cmake --build "$BUILD" -j"$(nproc)"
    ;;
test)
    cd "$BUILD" && ctest --output-on-failure "$@"
    ;;
run)
    "$0" package >/dev/null
    cd "$BUILD/portable" && exec wine ./fujinet-go-pmd85-windows.exe "$@"
    ;;
package)
    # What a user unzips (the CI artifact): the app, pmd85-headless and the
    # FujiNet runtime (fujinet.dll beside its data), as the install rules
    # put them in bin/.
    rm -rf "$BUILD/portable" "$BUILD/stage"
    cmake --install "$BUILD" --prefix "$BUILD/stage" >/dev/null
    mv "$BUILD/stage/bin" "$BUILD/portable"
    rm -rf "$BUILD/stage"
    echo "$BUILD/portable"
    ;;
vm-test)
    exec python3 -I "$REPO/tools/windows-vm-test.py" "$BUILD" "$@"
    ;;
dpi)
    dpi=${1:?usage: $0 dpi <96|120|144|192...>}
    wine reg add 'HKCU\Control Panel\Desktop' /v LogPixels /t REG_DWORD /d "$dpi" /f >/dev/null
    echo "Wine in $WINEPREFIX now at $dpi dpi"
    ;;
*)
    sed -n '2,26p' "$0" | sed 's/^# \{0,1\}//'
    exit 2
    ;;
esac
