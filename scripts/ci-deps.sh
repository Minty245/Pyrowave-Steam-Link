#!/bin/bash
# Steam Link Pyrowave - fetch and build the build dependencies into one folder (used by the GitHub workflow; works the
# same locally on Ubuntu 24.04 with the toolchains from docs/BUILDING.md installed).
#
#   scripts/ci-deps.sh ~/deps
#     -> ~/deps/pyrowave   the Steam Link Pyrowave fork (+ Granite), for PYROWAVE_SRC
#        ~/deps/openvr     an openvr checkout, for OPENVR_DIR
#        ~/deps/win        FreeType + RmlUi built with MinGW, for RMLUI_PREFIX
#
# Versions are pinned so builds are repeatable; change them here (the workflow's cache key is this file's hash).
set -euo pipefail
D="${1:?usage: ci-deps.sh <folder>}"
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
PYROWAVE_COMMIT=b46771b832aadf971af7ded25c05aa2e39d0b456   # Minty245/pyrowave, branch steam-link-pyrowave
OPENVR_TAG=v2.15.6
FREETYPE_TAG=VER-2-13-3
RMLUI_TAG=6.1
mkdir -p "$D"
D="$(cd "$D" && pwd)"
TC="$ROOT/cmake/x86_64-w64-mingw32.cmake"

echo "== Pyrowave fork $PYROWAVE_COMMIT"
rm -rf "$D/pyrowave"
git init -q "$D/pyrowave"
git -C "$D/pyrowave" fetch -q --depth 1 https://github.com/Minty245/pyrowave.git "$PYROWAVE_COMMIT"
git -C "$D/pyrowave" checkout -q FETCH_HEAD
(cd "$D/pyrowave" && bash checkout_granite.sh)

echo "== openvr $OPENVR_TAG"
rm -rf "$D/openvr"
git clone -q --depth 1 --branch "$OPENVR_TAG" https://github.com/ValveSoftware/openvr.git "$D/openvr"

echo "== FreeType $FREETYPE_TAG (MinGW)"
rm -rf "$D/src-freetype" "$D/b-freetype"
git clone -q --depth 1 --branch "$FREETYPE_TAG" https://gitlab.freedesktop.org/freetype/freetype.git "$D/src-freetype"
cmake -S "$D/src-freetype" -B "$D/b-freetype" -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_TOOLCHAIN_FILE="$TC" \
  -DCMAKE_INSTALL_PREFIX="$D/win" -DBUILD_SHARED_LIBS=OFF -DFT_DISABLE_ZLIB=ON -DFT_DISABLE_BZIP2=ON \
  -DFT_DISABLE_PNG=ON -DFT_DISABLE_HARFBUZZ=ON -DFT_DISABLE_BROTLI=ON >/dev/null
ninja -C "$D/b-freetype" install >/dev/null

echo "== RmlUi $RMLUI_TAG (MinGW)"
rm -rf "$D/src-rmlui" "$D/b-rmlui"
git clone -q --depth 1 --branch "$RMLUI_TAG" https://github.com/mikke89/RmlUi.git "$D/src-rmlui"
cmake -S "$D/src-rmlui" -B "$D/b-rmlui" -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_TOOLCHAIN_FILE="$TC" \
  -DCMAKE_INSTALL_PREFIX="$D/win" -DCMAKE_FIND_ROOT_PATH="$D/win" -DBUILD_SHARED_LIBS=OFF -DRMLUI_SAMPLES=OFF \
  -DBUILD_TESTING=OFF >/dev/null
ninja -C "$D/b-rmlui" install >/dev/null

rm -rf "$D/src-freetype" "$D/b-freetype" "$D/src-rmlui" "$D/b-rmlui"
echo "dependencies ready in $D"
