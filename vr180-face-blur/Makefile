# Convenience Makefile for VR180 Face Blur (OpenFX)
CC ?= gcc

.PHONY: all ofx test clean

all: ofx

ofx:
	./ofx/build.sh

test:
	mkdir -p build/tests
	$(CC) -O3 -std=gnu11 -Wall -Wextra -shared -fPIC -I. -Isrc tests/bench_lib.c src/*.c src/models.S -o build/tests/libfbtest.so -lm -lpthread
	python3 tests/test_engine.py

clean:
	rm -rf build
