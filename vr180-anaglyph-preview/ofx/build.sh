#!/usr/bin/env bash
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT_DIR="$(cd "$SCRIPT_DIR/.." && pwd)"
OFX_HEADERS="${OFX_HEADERS:-${OFX_INCLUDE_DIR:-$ROOT_DIR/openfx/include}}"
OUT_BUNDLE="$ROOT_DIR/build/VR180AnaglyphPreview.ofx.bundle"

if [ ! -d "$OFX_HEADERS" ]; then
    echo "Cloning official OpenFX C headers into $ROOT_DIR/openfx ..."
    git clone --depth 1 https://github.com/AcademySoftwareFoundation/openfx.git "$ROOT_DIR/openfx"
fi

if [ "$(uname -s)" = "Darwin" ]; then
    echo "Building macOS OFX binary..."
    mkdir -p "$OUT_BUNDLE/Contents/MacOS"
    clang -O3 -std=c11 -Wall -Wextra -dynamiclib -fPIC -fvisibility=hidden \
        -I"$OFX_HEADERS" \
        "$SCRIPT_DIR/vr180_anaglyph_ofx.c" \
        -o "$OUT_BUNDLE/Contents/MacOS/VR180AnaglyphPreview.ofx" \
        -lm
    cp "$SCRIPT_DIR/Info.plist" "$OUT_BUNDLE/Contents/Info.plist"
    echo "  -> $OUT_BUNDLE/Contents/MacOS/VR180AnaglyphPreview.ofx"
elif command -v gcc >/dev/null 2>&1; then
    echo "Building Linux x86-64 OFX binary..."
    mkdir -p "$OUT_BUNDLE/Contents/Linux-x86-64"
    gcc -O3 -std=c11 -Wall -Wextra -shared -fPIC -fvisibility=hidden \
        -I"$OFX_HEADERS" \
        "$SCRIPT_DIR/vr180_anaglyph_ofx.c" \
        -o "$OUT_BUNDLE/Contents/Linux-x86-64/VR180AnaglyphPreview.ofx" \
        -lm
    echo "  -> $OUT_BUNDLE/Contents/Linux-x86-64/VR180AnaglyphPreview.ofx"
fi

if command -v x86_64-w64-mingw32-gcc >/dev/null 2>&1; then
    echo "Cross-compiling Windows 64-bit OFX binary..."
    mkdir -p "$OUT_BUNDLE/Contents/Win64"
    x86_64-w64-mingw32-gcc -O3 -std=c11 -Wall -Wextra -shared -fvisibility=hidden \
        -I"$OFX_HEADERS" \
        "$SCRIPT_DIR/vr180_anaglyph_ofx.c" \
        -o "$OUT_BUNDLE/Contents/Win64/VR180AnaglyphPreview.ofx" \
        -lm -static-libgcc
    echo "  -> $OUT_BUNDLE/Contents/Win64/VR180AnaglyphPreview.ofx"
else
    echo "Note: x86_64-w64-mingw32-gcc not found; skipping Win64 build."
    echo "      On Ubuntu/WSL: sudo apt install -y gcc-mingw-w64-x86-64"
fi

echo "Done. Bundle location: $OUT_BUNDLE"
