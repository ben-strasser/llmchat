#!/bin/bash
# SPDX-License-Identifier: GPL-3.0-or-later
#
# Builds build-win/llm-penpal.exe on Linux. See BUILDING.md for the packages it needs.
# The first run is slow because the compiler and Qt are built from source.
set -e
cd "$(dirname "$0")"

JOBS=${JOBS:-$(nproc)}
TARGET=x86_64-w64-mingw32.static
MXE=$PWD/build-mxe
MXE_COMMIT=5dc0833c8bfdfffb6c87e2e653636979dd3a888e

# Parts of Qt that llm-penpal does not need. Explained in BUILDING.md.
QT_OPTIONS="
    -DFEATURE_openssl=OFF -DFEATURE_openssl_linked=OFF
    -DFEATURE_freetype=OFF -DFEATURE_system_freetype=OFF -DFEATURE_system_harfbuzz=OFF
    -DFEATURE_jpeg=OFF -DFEATURE_png=OFF -DFEATURE_imageformat_png=OFF
    -DFEATURE_brotli=OFF -DFEATURE_zstd=OFF
    -DINPUT_opengl=no -DFEATURE_opengl=OFF -DFEATURE_opengl_desktop=OFF
    -DFEATURE_opengl_dynamic=OFF -DFEATURE_dynamicgl=OFF
    -DFEATURE_mdiarea=OFF -DFEATURE_calendarwidget=OFF -DFEATURE_wizard=OFF
    -DFEATURE_dockwidget=OFF -DFEATURE_dbus=OFF -DFEATURE_testlib=OFF
    -DFEATURE_printsupport=OFF -DFEATURE_pdf=OFF -DFEATURE_tabletevent=OFF
    -DFEATURE_timezone=OFF -DFEATURE_mimetype_database=OFF -DFEATURE_topleveldomain=OFF
    -DFEATURE_optimize_size=ON"

echo "=== 1. Get MXE"
if [ ! -d "$MXE" ]; then
    git clone https://github.com/mxe/mxe.git "$MXE"
    git -C "$MXE" checkout --quiet $MXE_COMMIT
fi

echo "=== 2. Build the cross-compiler and Qt"
make -C "$MXE" MXE_TARGETS=$TARGET JOBS="$JOBS" \
    qt6-qtbase_CMAKE_OPTS="$(echo $QT_OPTIONS)" qt6-qtbase

echo "=== 3. Build llm-penpal"
export PATH="$MXE/usr/bin:$PATH"
"$MXE/usr/$TARGET/qt6/bin/qt-cmake" -S . -B build-win -DCMAKE_BUILD_TYPE=MinSizeRel
cmake --build build-win -j "$JOBS"

echo "=== Done: build-win/llm-penpal.exe"
