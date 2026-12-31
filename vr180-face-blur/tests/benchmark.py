#!/usr/bin/env python3
"""Speed benchmark: one still VR180 frame with four faces, rendered again and again.

Build the test library first (see README), then: python tests/benchmark.py [frames per case, default 150]
Prints the median and 95th percentile time per frame, and a checksum of the last picture: if it differs
between two versions of the code at the same number of frames, the output has changed. FB_TEST_LIB selects another build of the
library, FB_THREADS the number of threads. Close other programs, and compare several runs.

The frame never changes, so moving faces and lost tracks are not covered, and a cache for unchanged
frames would look fast here without helping real video.
"""
import hashlib
import os
import sys
import numpy as np
from PIL import Image

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import fb
from fb import Engine, background, direction, params, scene

SPOTS = {"a": (0, 0, 1.2), "b": (-40, 8, 2), "c": (45, -12, 1.6), "d": (-70, -35, 1.3)}     # yaw, pitch, metres
WARM_UP = 3


def frame(w):
    people = [(np.array(Image.open(os.path.join(fb.HERE, "data", f"face_{k}.jpg")).convert("RGB")), direction(*v), .42, 0)
              for k, v in SPOTS.items()]
    f = scene(w, background(w, w, 3), people)
    return np.concatenate([f, np.full(f.shape[:2] + (1,), 255, np.uint8)], -1)


def main():
    n = int(sys.argv[1]) if len(sys.argv) > 1 else 150
    if n < 1: sys.exit("at least 1 frame per case")
    for w in (2048, 4096):
        src = frame(w); out = np.empty_like(src)
        e = Engine(); e.render(src, 0, params(view=1)); mem = e.memory()[0]
        me = min(e.faces(), key=lambda q: abs(q.lon) + abs(q.lat)).person       # the face in the middle
        for name, p in (("blur all", params()), ("keep one", params(faces=str(me).encode()))):
            e = Engine(); e.set_memory(mem); ms = []
            for t in range(n + WARM_UP):
                e.render(src, t, p, out); s = e.stats()
                ms.append(s.prepare + s.detect + s.track + s.identify + s.render)
            ms = ms[WARM_UP:]
            print(f"{2 * w}x{w} {name}: median {np.median(ms):5.1f} ms, p95 {np.percentile(ms, 95):5.1f} ms, "
                  f"{e.stats().faces} faces, output {hashlib.sha256(out).hexdigest()[:12]}", flush=True)


if __name__ == "__main__":
    main()
