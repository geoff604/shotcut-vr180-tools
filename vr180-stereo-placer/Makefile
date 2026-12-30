# Convenience Makefile for VR180 Stereo Placer (OpenFX & frei0r)
OFX_HEADERS ?= openfx/include
BUNDLE_DIR  ?= build/VR180StereoPlacer.ofx.bundle
FREI0R_DIR  ?= build/frei0r
CC          ?= gcc
MINGW_CC    ?= x86_64-w64-mingw32-gcc
CFLAGS_BASE := -O3 -std=c11 -Wall -Wextra
ifdef NO_BYTE
  OFX_EXTRA := -DVR180_NO_BYTE_DEPTH
endif

.PHONY: all ofx-linux ofx-win64 frei0r-linux frei0r-win64 headers test clean

all: ofx-linux frei0r-linux

headers:
	@if [ ! -d "$(OFX_HEADERS)" ]; then git clone --depth 1 https://github.com/AcademySoftwareFoundation/openfx.git openfx; fi

ofx-linux: headers
	mkdir -p $(BUNDLE_DIR)/Contents/Linux-x86-64
	$(CC) $(CFLAGS_BASE) -shared -fPIC -fvisibility=hidden $(OFX_EXTRA) -I$(OFX_HEADERS) ofx/vr180_stereo_place_ofx.c -o $(BUNDLE_DIR)/Contents/Linux-x86-64/VR180StereoPlacer.ofx -lm -lpthread

ofx-win64: headers
	mkdir -p $(BUNDLE_DIR)/Contents/Win64
	$(MINGW_CC) $(CFLAGS_BASE) -shared -fvisibility=hidden $(OFX_EXTRA) -I$(OFX_HEADERS) ofx/vr180_stereo_place_ofx.c -o $(BUNDLE_DIR)/Contents/Win64/VR180StereoPlacer.ofx -lm -static-libgcc

frei0r-linux:
	mkdir -p $(FREI0R_DIR)
	$(CC) $(CFLAGS_BASE) -shared -fPIC frei0r/vr180_stereo_place.c -o $(FREI0R_DIR)/vr180_stereo_place.so -lm

frei0r-win64:
	mkdir -p $(FREI0R_DIR)
	$(MINGW_CC) $(CFLAGS_BASE) -shared -DFREI0R_PLUGIN frei0r/vr180_stereo_place.c -o $(FREI0R_DIR)/vr180_stereo_place.dll -lm -static-libgcc

test:
	python3 tests/verify_math.py

clean:
	rm -rf build
