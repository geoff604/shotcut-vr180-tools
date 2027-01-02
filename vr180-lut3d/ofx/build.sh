#!/usr/bin/env bash
# Builds VR180Lut3D.ofx.bundle for this system (Linux, macOS, or Windows with Git Bash),
# plus Win64 when a MinGW cross compiler is installed.
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$ROOT_DIR"
OFX_HEADERS="${OFX_HEADERS:-${OFX_INCLUDE_DIR:-$ROOT_DIR/openfx/include}}"
BUNDLE="build/VR180Lut3D.ofx.bundle"

if [ ! -d "$OFX_HEADERS" ]; then
    echo "Cloning official OpenFX C headers into $ROOT_DIR/openfx ..."
    git clone --depth 1 https://github.com/AcademySoftwareFoundation/openfx.git "$ROOT_DIR/openfx"
fi

build() {   # directory, compiler, extra flags...
    local dir="$BUNDLE/Contents/$1" cc="$2"
    shift 2
    mkdir -p "$dir"
    "$cc" -O3 -std=gnu11 -Wall -Wextra -fvisibility=hidden -I"$OFX_HEADERS" ofx/vr180_lut3d_ofx.c "$@" -lm -o "$dir/VR180Lut3D.ofx"
    echo "  -> $dir/VR180Lut3D.ofx"
}

case "$(uname -s)" in
Darwin)
    build MacOS "${CC:-clang}" -dynamiclib -fPIC ;;
MINGW*|MSYS*|CYGWIN*)
    build Win64 "${CC:-gcc}" -shared -static-libgcc ;;
*)
    build Linux-x86-64 "${CC:-gcc}" -shared -fPIC -pthread
    if command -v x86_64-w64-mingw32-gcc >/dev/null 2>&1; then
        build Win64 x86_64-w64-mingw32-gcc -shared -static-libgcc
    fi ;;
esac

mkdir -p "$BUNDLE/Contents/Resources"
cp ofx/Info.plist "$BUNDLE/Contents/Info.plist"
cp LICENSE "$BUNDLE/Contents/Resources/"
echo "Done. Bundle location: $ROOT_DIR/$BUNDLE"
