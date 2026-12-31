#!/usr/bin/env bash
# Builds VR180FaceBlur.ofx.bundle for this system (Linux, macOS, or Windows with Git Bash),
# plus Win64 when a MinGW cross compiler is installed.
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$ROOT_DIR"
OFX_HEADERS="${OFX_HEADERS:-${OFX_INCLUDE_DIR:-$ROOT_DIR/openfx/include}}"
BUNDLE="build/VR180FaceBlur.ofx.bundle"
SOURCES=(ofx/vr180_face_blur_ofx.c src/*.c src/models.S)
FLAGS=(-O3 -std=gnu11 -Wall -Wextra -fvisibility=hidden -I. -Isrc)

if [ ! -d "$OFX_HEADERS" ]; then
    echo "Cloning official OpenFX C headers into $ROOT_DIR/openfx ..."
    git clone --depth 1 https://github.com/AcademySoftwareFoundation/openfx.git "$ROOT_DIR/openfx"
fi

build() {   # directory, compiler, extra flags...
    local dir="$BUNDLE/Contents/$1" cc="$2"
    shift 2
    mkdir -p "$dir"
    "$cc" "${FLAGS[@]}" -I"$OFX_HEADERS" "${SOURCES[@]}" "$@" -o "$dir/VR180FaceBlur.ofx"
    echo "  -> $dir/VR180FaceBlur.ofx"
}
# The assembler flag works around GCC not aligning 32-byte stack slots on Windows.
WIN=(-shared -static -Wa,-muse-unaligned-vector-move)

case "$(uname -s)" in
Darwin)
    build MacOS "${CC:-clang}" -dynamiclib -fPIC -lm ;;
MINGW*|MSYS*|CYGWIN*)
    build Win64 "${CC:-gcc}" "${WIN[@]}" -lm ;;
*)
    build Linux-x86-64 "${CC:-gcc}" -shared -fPIC -lm
    if command -v x86_64-w64-mingw32-gcc >/dev/null 2>&1; then
        build Win64 x86_64-w64-mingw32-gcc "${WIN[@]}" -lm
    fi ;;
esac

mkdir -p "$BUNDLE/Contents/Resources"
cp ofx/Info.plist "$BUNDLE/Contents/Info.plist"
cp LICENSE THIRD_PARTY_NOTICES.md "$BUNDLE/Contents/Resources/"
echo "Done. Bundle location: $ROOT_DIR/$BUNDLE"
