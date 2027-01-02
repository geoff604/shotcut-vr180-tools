# Convenience Makefile for VR180 LUT (3D) (OpenFX)
CC ?= gcc

.PHONY: all ofx test clean

all: ofx

ofx:
	./ofx/build.sh

test:
	mkdir -p build/tests
	$(CC) -O2 -std=gnu11 -Wall -Wextra tests/test_lut3d_core.c -o build/tests/test_lut3d_core -lm -lpthread
	cd build/tests && ./test_lut3d_core

clean:
	rm -rf build
