# Speed log

## Benchmark for future measurements

`python tests/benchmark.py`, after building the test library as described in the [README](../README.md#speed). It uses the
public-domain faces in `tests/data`. Reference on the machine below, median / p95 in ms, three alternated runs:

| Case | 010e683 | 90d68c8 | Output checksum (both) |
|---|---|---|---|
| 4096x2048 blur all | 20.9 / 21.2, 24.5 / 26.0, 25.4 / 28.2 | 20.8 / 22.0, 22.6 / 24.6, 22.2 / 24.6 | 1bbb0f1fe4cd |
| 4096x2048 keep one | 21.8 / 34.6, 25.2 / 42.4, 25.6 / 42.5 | 21.9 / 30.7, 23.6 / 34.0, 22.9 / 31.5 | d27320b87986 |
| 8192x4096 blur all | 38.1 / 43.1, 38.6 / 40.1, 39.7 / 41.4 | 35.1 / 38.2, 34.9 / 37.5, 34.4 / 36.4 | b000cbe9abe1 |
| 8192x4096 keep one | 40.0 / 53.7, 41.3 / 57.3, 42.1 / 56.6 | 36.9 / 42.0, 36.9 / 42.8, 36.8 / 41.4 | cb7fa6ca31ba |

The first run was on a cooler CPU. These versions report six faces: the four real ones and two false detections in the
synthetic background. Later versions check new faces a second time and report only the four real ones, so their checksums
differ from this table. Checksums belong to the default 150 frames and can differ on another CPU type or compiler, so compare versions on the same machine.

The rest of this page describes the optimization of 2026-12-31, which used an earlier benchmark with other photos. Its
times cannot be compared with the ones above.

## Earlier benchmark command (fixed on 2026-12-31, before any code change)

Build, from `vr180-face-blur` in Git Bash:

```bash
gcc -O3 -std=gnu11 -Wa,-muse-unaligned-vector-move -shared -static -I. -Isrc tests/bench_lib.c src/*.c src/models.S -lm -o build/tests/fbtest.dll
```

One run:

```bash
S=...    # folder with perf.py, its Python environment and frames
for w in 2048 4096; do $S/venv/Scripts/python $S/perf.py $w 150; done
```

`perf.py` sha256 `95100d1f…bf19ba89`, frames `perf2048.npy` `e1b3bc05…e79a97d` and `perf4096.npy` `2d32844d…02e1a129`.
It is not in the repository because its frames are made from photos of the LFW (Labeled Faces in the Wild) research data set.

It renders one still frame with four faces 150 times. A cache for unchanged frames would therefore look
extremely fast here and do nothing for real video, so such a cache does not count as a speedup.

Machine: Core i7-10700 (8 cores, 16 threads), Windows 11, GCC 16.2.0, 16 worker threads.

## Baseline: commit 010e683

Total time per frame in ms, median / p95:

| Case | Run 1 | Run 2 | Run 3 |
|---|---|---|---|
| 4096x2048 blur all | 20.9 / 23.9 | 22.4 / 24.3 | 22.6 / 23.4 |
| 4096x2048 keep #1 | 21.7 / 35.3 | 23.4 / 39.4 | 23.4 / 38.9 |
| 8192x4096 blur all | 33.9 / 35.2 | 35.3 / 37.3 | 35.1 / 36.6 |
| 8192x4096 keep #1 | 35.2 / 49.2 | 36.7 / 52.7 | 35.9 / 51.9 |

At 8K about 18 ms are copying and sampling, 14 ms detection, 3 ms everything else.

## Result

Same command, three runs per version, versions alternated so that CPU temperature affects them equally.
Median / p95 in ms:

| Case | Run | Before | + overlap | + recognizer | + sampling (final) |
|---|---|---|---|---|---|
| 4096x2048 blur all | 1 | 21.4 / 22.2 | 20.8 / 21.6 | 20.8 / 21.6 | 19.9 / 21.0 |
| 4096x2048 blur all | 2 | 23.0 / 24.0 | 21.1 / 22.0 | 21.1 / 21.8 | 20.9 / 23.6 |
| 4096x2048 blur all | 3 | 23.0 / 23.4 | 21.0 / 22.5 | 20.8 / 21.6 | 19.9 / 20.9 |
| 4096x2048 keep #1 | 1 | 22.4 / 38.3 | 21.5 / 36.3 | 21.8 / 30.0 | 21.2 / 29.4 |
| 4096x2048 keep #1 | 2 | 23.6 / 38.6 | 22.1 / 37.3 | 21.9 / 31.2 | 21.3 / 29.7 |
| 4096x2048 keep #1 | 3 | 23.4 / 39.1 | 21.7 / 35.7 | 21.8 / 29.7 | 20.8 / 29.3 |
| 8192x4096 blur all | 1 | 34.7 / 35.6 | 30.6 / 32.5 | 30.4 / 32.3 | 30.1 / 31.4 |
| 8192x4096 blur all | 2 | 35.2 / 36.3 | 30.5 / 32.2 | 31.3 / 34.7 | 30.3 / 32.8 |
| 8192x4096 blur all | 3 | 35.3 / 37.8 | 30.1 / 31.9 | 30.3 / 32.2 | 29.8 / 31.0 |
| 8192x4096 keep #1 | 1 | 35.8 / 50.0 | 32.2 / 42.8 | 31.8 / 34.2 | 31.5 / 33.9 |
| 8192x4096 keep #1 | 2 | 36.4 / 51.3 | 31.7 / 42.3 | 35.5 / 42.4 | 32.1 / 37.4 |
| 8192x4096 keep #1 | 3 | 36.1 / 50.5 | 31.5 / 41.4 | 31.5 / 33.9 | 31.0 / 33.3 |

- **Overlap:** copying (limited by memory) and detection (limited by arithmetic) run side by side instead of one after the other.
- **Recognizer:** leftover pixels are computed together, and weights of the deep layers are expanded once per layer instead of once per row.
- **Sampling:** SSE2 for the main view and integer arithmetic for the polar views, 8-bit only. The gain is small, close to the variation between runs.

The output is unchanged: 61 digests of pixels, face data and face memory (all formats, layouts, views,
detail levels, motion, out-of-order frames, portable kernels) and real 8-bit and 10-bit `melt` exports are bit-identical to 010e683.

Tried and dropped, because the gain was missing or tiny: unrolled depthwise kernels, smaller weight blocks, copying and sampling
in one job, other job orders, fewer threads.

## Limits on this computer

- Copying one 8192x4096 RGBA frame takes 11 ms, with one thread or sixteen: the memory is the limit.
- The detector tiles need about 11 ms on all cores, and the 1x1 convolutions already reach about 85% of the peak speed of one core.
