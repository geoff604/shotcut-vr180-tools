#!/usr/bin/env bash
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT_DIR="$(cd "$SCRIPT_DIR/.." && pwd)"
OUT_DIR="$ROOT_DIR/build/frei0r"
mkdir -p "$OUT_DIR"

if [ "$(uname -s)" = "Darwin" ]; then
    echo "Building macOS frei0r plugin..."
    clang -O3 -std=c11 -Wall -Wextra -dynamiclib -fPIC \
        "$SCRIPT_DIR/vr180_stereo_place.c" \
        -o "$OUT_DIR/vr180_stereo_place.so" -lm
    echo "  -> $OUT_DIR/vr180_stereo_place.so"
elif command -v gcc >/dev/null 2>&1; then
    echo "Building native Linux frei0r plugin..."
    gcc -O3 -std=c11 -Wall -Wextra -shared -fPIC \
        "$SCRIPT_DIR/vr180_stereo_place.c" \
        -o "$OUT_DIR/vr180_stereo_place.so" -lm
    echo "  -> $OUT_DIR/vr180_stereo_place.so"
fi

if command -v x86_64-w64-mingw32-gcc >/dev/null 2>&1; then
    echo "Cross-compiling Windows 64-bit frei0r DLL..."
    x86_64-w64-mingw32-gcc -O3 -std=c11 -Wall -Wextra -shared -DFREI0R_PLUGIN \
        "$SCRIPT_DIR/vr180_stereo_place.c" \
        -o "$OUT_DIR/vr180_stereo_place.dll" -lm -static-libgcc
    echo "  -> $OUT_DIR/vr180_stereo_place.dll"
else
    echo "Note: x86_64-w64-mingw32-gcc not found; skipping Win64 DLL build."
    echo "      On Ubuntu/WSL: sudo apt install -y frei0r-plugins-dev gcc-mingw-w64-x86-64"
fi
