# Convenience Makefile for VR180 Anaglyph Preview (OpenFX & frei0r)
OFX_HEADERS ?= openfx/include
BUNDLE_DIR  ?= build/VR180AnaglyphPreview.ofx.bundle
FREI0R_DIR  ?= build/frei0r
CC          ?= gcc
MINGW_CC    ?= x86_64-w64-mingw32-gcc
CFLAGS_BASE := -O3 -std=c11 -Wall -Wextra

.PHONY: all headers ofx-linux ofx-win64 frei0r-linux frei0r-win64 test clean

all: ofx-linux frei0r-linux

headers:
	@if [ ! -d "$(OFX_HEADERS)" ]; then git clone --depth 1 https://github.com/AcademySoftwareFoundation/openfx.git openfx; fi

ofx-linux: headers
	mkdir -p $(BUNDLE_DIR)/Contents/Linux-x86-64
	$(CC) $(CFLAGS_BASE) -shared -fPIC -fvisibility=hidden -I$(OFX_HEADERS) ofx/vr180_anaglyph_ofx.c -o $(BUNDLE_DIR)/Contents/Linux-x86-64/VR180AnaglyphPreview.ofx -lm

ofx-win64: headers
	mkdir -p $(BUNDLE_DIR)/Contents/Win64
	$(MINGW_CC) $(CFLAGS_BASE) -shared -fvisibility=hidden -I$(OFX_HEADERS) ofx/vr180_anaglyph_ofx.c -o $(BUNDLE_DIR)/Contents/Win64/VR180AnaglyphPreview.ofx -lm -static-libgcc

frei0r-linux:
	mkdir -p $(FREI0R_DIR)
	$(CC) $(CFLAGS_BASE) -shared -fPIC frei0r/vr180_anaglyph_preview.c -o $(FREI0R_DIR)/vr180_anaglyph_preview.so -lm

frei0r-win64:
	mkdir -p $(FREI0R_DIR)
	$(MINGW_CC) $(CFLAGS_BASE) -shared frei0r/vr180_anaglyph_preview.c -o $(FREI0R_DIR)/vr180_anaglyph_preview.dll -lm -static-libgcc

test:
	python3 tests/verify_anaglyph.py
	mkdir -p build/tests
	$(CC) $(CFLAGS_BASE) -I. tests/test_anaglyph_core.c -o build/tests/test_anaglyph_core -lm
	./build/tests/test_anaglyph_core

clean:
	rm -rf build
