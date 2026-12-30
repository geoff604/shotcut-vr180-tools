#!/usr/bin/env bash
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT_DIR="$(cd "$SCRIPT_DIR/.." && pwd)"
OFX_HEADERS="${OFX_HEADERS:-$ROOT_DIR/openfx/include}"
OUT_BUNDLE="$ROOT_DIR/build/VR180StereoPlacer.ofx.bundle"
EXTRA_CFLAGS="${EXTRA_CFLAGS:-}"

if [ ! -d "$OFX_HEADERS" ]; then
    echo "Cloning official OpenFX C headers into $ROOT_DIR/openfx ..."
    git clone --depth 1 https://github.com/AcademySoftwareFoundation/openfx.git "$ROOT_DIR/openfx"
fi

# Pass NO_BYTE=1 to refuse 8-bit timelines outright: NO_BYTE=1 ./ofx/build.sh
if [ "${NO_BYTE:-0}" = "1" ]; then
    EXTRA_CFLAGS="$EXTRA_CFLAGS -DVR180_NO_BYTE_DEPTH"
    echo "Building strictly high-bit-depth plugin (-DVR180_NO_BYTE_DEPTH)"
fi

if [ "$(uname -s)" = "Darwin" ]; then
    echo "Building macOS OFX binary..."
    mkdir -p "$OUT_BUNDLE/Contents/MacOS"
    # shellcheck disable=SC2086
    clang -O3 -std=c11 -Wall -Wextra -dynamiclib -fPIC -fvisibility=hidden $EXTRA_CFLAGS \
        -I"$OFX_HEADERS" \
        "$SCRIPT_DIR/vr180_stereo_place_ofx.c" \
        -o "$OUT_BUNDLE/Contents/MacOS/VR180StereoPlacer.ofx" \
        -lm -lpthread
    cp "$SCRIPT_DIR/Info.plist" "$OUT_BUNDLE/Contents/Info.plist"
    echo "  -> $OUT_BUNDLE/Contents/MacOS/VR180StereoPlacer.ofx"
elif command -v gcc >/dev/null 2>&1; then
    echo "Building Linux x86-64 OFX binary..."
    mkdir -p "$OUT_BUNDLE/Contents/Linux-x86-64"
    # shellcheck disable=SC2086
    gcc -O3 -std=c11 -Wall -Wextra -shared -fPIC -fvisibility=hidden $EXTRA_CFLAGS \
        -I"$OFX_HEADERS" \
        "$SCRIPT_DIR/vr180_stereo_place_ofx.c" \
        -o "$OUT_BUNDLE/Contents/Linux-x86-64/VR180StereoPlacer.ofx" \
        -lm -lpthread
    echo "  -> $OUT_BUNDLE/Contents/Linux-x86-64/VR180StereoPlacer.ofx"
fi

if command -v x86_64-w64-mingw32-gcc >/dev/null 2>&1; then
    echo "Cross-compiling Windows 64-bit OFX binary..."
    mkdir -p "$OUT_BUNDLE/Contents/Win64"
    # shellcheck disable=SC2086
    x86_64-w64-mingw32-gcc -O3 -std=c11 -Wall -Wextra -shared -fvisibility=hidden $EXTRA_CFLAGS \
        -I"$OFX_HEADERS" \
        "$SCRIPT_DIR/vr180_stereo_place_ofx.c" \
        -o "$OUT_BUNDLE/Contents/Win64/VR180StereoPlacer.ofx" \
        -lm -static-libgcc
    echo "  -> $OUT_BUNDLE/Contents/Win64/VR180StereoPlacer.ofx"
else
    echo "Note: x86_64-w64-mingw32-gcc not found; skipping Win64 build."
    echo "      On Ubuntu/WSL: sudo apt install -y gcc-mingw-w64-x86-64"
fi

echo "Done. Bundle location: $OUT_BUNDLE"
