#!/usr/bin/env python3
"""End-to-end tests of the face blur engine on rendered VR180 scenes.

Build the test library first (see README), then: python tests/test_engine.py [name ...]
Needs numpy and Pillow.
"""
import ctypes as C
import os
import subprocess
import sys
import time
import numpy as np
from PIL import Image

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import fb
from fb import Engine, background, direction, params, scene

W = 1536
FACES = {c: np.array(Image.open(os.path.join(fb.HERE, "data", f"face_{c}.jpg")).convert("RGB")) for c in "abcd"}
SPOTS = {"a": (0, 0, 1.0), "b": (-38, 6, 1.2), "c": (35, -10, 1.2), "d": (-62, -28, 1.0)}
BG = background(W, W, 3)


def make(spots=SPOTS, bg=BG):
    return scene(bg.shape[0], bg, [(FACES[k[0]], direction(*v), .42, 0) for k, v in spots.items()])


def box(img, spot, eye, half=.3):
    """Pixels around the middle of a face (about eyes to mouth), for one eye."""
    h = img.shape[0]; ew = img.shape[1] // 2
    p = direction(*spot) - [(-.5 + eye) * .064, 0, 0]; d = np.linalg.norm(p)
    lon, lat = np.arctan2(p[0], p[2]), np.arcsin(p[1] / d)
    r = np.arctan(.42 / 2 / d) * half
    x, y = (lon / np.pi + .5) * ew + eye * ew, (.5 - lat / np.pi) * h
    rx, ry = r / np.pi * ew / np.cos(lat), r / np.pi * h
    return slice(int(y - ry), int(y + ry)), slice(int(x - rx), int(x + rx))


def detail(a):
    """Fine detail: what is left after a small box blur, i.e. eyes, nose and mouth edges."""
    g = a[..., :3].astype(np.float64).mean(-1)
    return np.abs(np.diff(g, axis=0)).mean() + np.abs(np.diff(g, axis=1)).mean()


def state(src, out, spot):
    """'blurred', 'kept' or 'mixed' over both eyes."""
    r = []
    for e in (0, 1):
        b = box(src, spot, e)
        if np.array_equal(src[b], out[b]): r.append("kept")
        else: r.append("blurred" if detail(out[b]) < .35 * detail(src[b]) else "mixed")
    return r[0] if r[0] == r[1] else "mixed"


def states(src, out, spots=SPOTS):
    return {k: state(src, out, v) for k, v in spots.items()}


def setup(src=None):
    """Runs the Setup view; returns the memory text and the number shown on each face."""
    e = Engine(); src = make() if src is None else src
    for t in range(3): e.render(src, t, params(view=1))
    num = {}
    for q in e.faces():
        k = min(SPOTS, key=lambda s: abs(np.radians(SPOTS[s][0]) - q.lon) + abs(np.radians(SPOTS[s][1]) - q.lat))
        num[k] = q.person
    assert sorted(num) == list("abcd") and all(num.values()) and len(set(num.values())) == 4, num
    return e.memory()[0], num


def names(num, *ks): return ", ".join(str(num[k]) for k in ks).encode()


def test_first_frame_blurs_everyone():
    src = make()
    for d in (0, 1, 2):
        out = Engine().render(src, 0, params(detail=d))
        assert set(states(src, out).values()) == {"blurred"}, (d, states(src, out))
        far = np.s_[:W // 8]                    # nothing up there
        assert np.array_equal(src[far], out[far])


def test_keep_and_only():
    src = make(); mem, num = setup(src)
    for keep in ("a", "b", "ad", "abcd"):
        for mode in (0, 1):
            e = Engine(); e.set_memory(mem)
            for t in range(2): out = e.render(src, t, params(mode=mode, faces=names(num, *keep)))
            want = {k: ("kept" if (k in keep) == (mode == 0) else "blurred") for k in SPOTS}
            assert states(src, out) == want, (keep, mode, states(src, out))


def test_unknown_number_blurs_everyone():
    src = make(); mem, _ = setup(src)
    for text in (b"999", b"", b"abc", b"-1", b"99999999999999999999", b",,;"):
        e = Engine(); e.set_memory(mem if text != b"" else b"")
        out = e.render(src, 0, params(faces=text))
        if text != b"-1": assert set(states(src, out).values()) == {"blurred"}, (text, states(src, out))


def test_formats_agree():
    src = make(); mem, num = setup(src); ref = None
    for dt, k in ((np.uint8, 1), (np.uint16, 257), (np.float32, 1 / 255)):
        for nc in (3, 4):
            s = (src * dt(k)).astype(dt)
            if nc == 4: s = np.concatenate([s, np.full(s.shape[:2] + (1,), 77 * k, dt)], -1).astype(dt)
            e = Engine(); e.set_memory(mem)
            out = e.render(s, 0, params(faces=names(num, "a")))
            assert states(s, out) == {"a": "kept", "b": "blurred", "c": "blurred", "d": "blurred"}, (dt, nc)
            if nc == 4: assert np.array_equal(out[..., 3], s[..., 3])
            v = out[..., :3].astype(np.float64) / k
            if ref is None: ref = v
            else: assert np.abs(v - ref).max() < 3, (dt, nc, np.abs(v - ref).max())


def test_float_extremes():
    s = (make() / 255).astype(np.float32); s[10:20, 10:200] = np.nan; s[30:40] = np.inf; s[50:60] = -1e30; s[700:710, 700:720] = 1e30
    out = Engine().render(s, 0, params())
    assert state(s, out, SPOTS["b"]) == "blurred"


def test_layouts():
    src = make(); left = np.ascontiguousarray(src[:, :W])
    out = Engine().render(left, 0, params(layout=1))
    for k, v in SPOTS.items(): assert detail(out[box(src, v, 0)]) < .35 * detail(src[box(src, v, 0)]), k
    flat = np.full((720, 1280, 3), 90, np.uint8)
    for i, k in enumerate("abcd"): flat[200:456, 40 + 310 * i:296 + 310 * i] = FACES[k]
    out = Engine().render(flat, 0, params(layout=3))
    for i in range(4): assert detail(out[280:360, 130 + 310 * i:210 + 310 * i]) < .35 * detail(flat[280:360, 130 + 310 * i:210 + 310 * i]), i
    sbs = np.concatenate([flat, np.roll(flat, -12, 1)], 1)
    out = Engine().render(sbs, 0, params(layout=2))
    l, r = out[:, :1280], out[:, 1280:]
    for i in range(4):
        a = l[270:370, 120 + 310 * i:220 + 310 * i].astype(int); b = r[270:370, 108 + 310 * i:208 + 310 * i].astype(int)
        assert np.abs(a - b).max() <= 6, (i, np.abs(a - b).max())       # same patch at the same depth


def test_stereo_depth():
    src = make(); e = Engine(); e.render(src, 0, params())
    for k in SPOTS:
        q = min(e.faces(), key=lambda q: abs(np.radians(SPOTS[k][0]) - q.lon) + abs(np.radians(SPOTS[k][1]) - q.lat))
        a, b = (direction(*SPOTS[k]) - [s * .032, 0, 0] for s in (-1, 1))
        want = np.arctan2(a[0], a[2]) - np.arctan2(b[0], b[2])
        assert abs(q.disparity - want) < max(.06 * want, .012 * q.w), (k, q.disparity, want)   # about one detector pixel


def test_memory():
    src = make(); mem, num = setup(src)
    allowed = set(b"ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_.")
    assert set(mem) <= allowed          # '=' or ';' would be read as keyframes by MLT
    e = Engine(); e.set_memory(mem); e.render(src, 0, params(view=1))
    assert e.memory()[0] == mem         # reloading a project changes nothing
    e.set_memory(b""); e.render(src, 1, params(view=1))
    old = {q.person for q in e.faces()}
    assert not old & set(num.values()), "numbers must not be reused after a reset"
    r = np.random.default_rng(1)        # damaged text must be harmless
    for i in range(150):
        b = bytearray(mem)
        for _ in range(r.integers(1, 12)): b[r.integers(len(b))] = r.integers(1, 256)
        if i % 3 == 0: b = b[:r.integers(len(b))]
        if i % 7 == 0: b = b * 40
        e.set_memory(bytes(b)); e.memory()
    e.set_memory(bytes(b)); assert set(states(src, e.render(src, 2, params())).values()) == {"blurred"}


def test_letters():
    """Faces too small for a number get a letter, which works in a separate engine (the export process)."""
    def frame(i, size=None):            # a small far face that drifts, and a clear one
        spots = {"b": (-30 + .1 * i, 5, size or 1.6), "a": (25, 0, 1.0)}
        big = make(spots); return big.reshape(W // 4, 4, W // 2, 4, 3).mean((1, 3)).round().astype(np.uint8)
    def far(e): return min(e.faces(), key=lambda q: abs(np.radians(-32) - q.lon))
    def near(e): return min(e.faces(), key=lambda q: abs(np.radians(25) - q.lon))
    frames = [frame(i) for i in range(12)]; e = Engine(); seen = set()
    for t, f in enumerate(frames): e.render(f, 100 + t, params(view=1, detail=2)); seen.add((far(e).person, far(e).label))
    assert seen == {(0, 1)}, seen           # A all the way
    assert near(e).person and not near(e).label
    mem = e.memory()[0]
    assert set(mem) <= set(b"ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_.")
    for text, mode, want in ((b"A", 0, 0), (b"a", 0, 0), (b"7, A-C", 0, 0), (b"B", 0, 1), (b"AA", 0, 1), (b"", 0, 1), (b"A", 1, 1), (b"B", 1, 0)):
        x = Engine(); x.set_memory(mem)
        for t, f in enumerate(frames):
            x.render(f, 100 + t, params(detail=2, mode=mode, faces=text))
            if t: assert far(x).blurred == want and near(x).blurred == (mode == 0), (text, mode, t)
        assert x.memory()[0] == mem
    def blurred(img, t):
        x = Engine(); x.set_memory(mem); [x.render(img, t + i, params(detail=2, faces=b"A")) for i in (0, 1)]; return all(q.blurred for q in x.faces())
    assert not blurred(frames[10], 110)
    assert blurred(frames[10], 400), "another time"
    assert blurred(frames[10][:, ::-1].copy(), 110), "another place"
    x = Engine(); x.set_memory(mem)         # it comes closer and turns out to be a clear face
    for t in range(24): x.render(frame(t, 1.6 - .03 * t), 100 + t, params(detail=2, faces=b"A"))
    assert far(x).blurred, "a letter must not uncover a clear face"
    r = np.random.default_rng(2)            # damaged text must be harmless
    for i in range(150):
        b = bytearray(mem)
        for _ in range(r.integers(1, 12)): b[r.integers(len(b))] = r.integers(1, 256)
        x.set_memory(bytes(b[:r.integers(len(b))] if i % 3 == 0 else b)); x.render(frames[0], 100, params(view=1, detail=2, faces=b"A"))


def test_zones():
    src = make(); y, x = box(src, (10, 40, 2), 0)
    out = Engine().render(src, 0, params(zone=1, zone_x=50 + 10 / 1.8, zone_y=50 - 40 / 1.8, zone_size=15))
    assert not np.array_equal(src[y, x], out[y, x])
    yaw, pitch, _ = SPOTS["b"]
    out = Engine().render(src, 0, params(zone=2, zone_x=50 + yaw / 1.8, zone_y=50 - pitch / 1.8, zone_size=12))
    assert states(src, out) == {"a": "blurred", "b": "kept", "c": "blurred", "d": "blurred"}, states(src, out)


def test_strides_and_in_place():
    src = make(); ref = Engine().render(src, 0, params()); h, w, nc = src.shape; row = w * nc; pad = 37
    l = fb.lib(); ptr = lambda a, off=0: C.c_void_p(a.ctypes.data + off)
    def raw(a, ao, ast, b, bo, bst):
        e = Engine()
        assert l.t_render_raw(e.e, fb._pool, ptr(a, ao), C.c_ssize_t(ast), ptr(b, bo), C.c_ssize_t(bst), w, h, nc, 8, C.c_double(0), C.byref(params())) == 0
    a = src.copy(); raw(a, 0, row, a, 0, row); assert np.array_equal(a, ref)
    s = np.full((h, row + pad), 123, np.uint8); s[::-1, :row] = src.reshape(h, row); d = np.full_like(s, 45)
    raw(s, (h - 1) * (row + pad), -(row + pad), d, (h - 1) * (row + pad), -(row + pad))
    assert np.array_equal(d[::-1, :row].reshape(ref.shape), ref) and (d[:, row:] == 45).all()


def test_odd_sizes():
    r = np.random.default_rng(0)
    for w, h in ((16, 16), (17, 23), (64, 2000), (3001, 31), (333, 111), (1279, 719), (2, 2)):
        im = r.integers(0, 256, (h, w, 4), np.uint8)
        for lay in range(4):
            for v in (0, 1, 2):
                out = np.empty_like(im)
                rc = fb.lib().t_render(_E.e, fb._pool, im.ctypes.data_as(C.c_void_p), out.ctypes.data_as(C.c_void_p), w, h, 4, 8,
                                       C.c_double(0), C.byref(params(layout=lay, view=v, zone=1, detail=2)))
                assert (rc == 0) == (w >= 16), (w, h, lay, rc)


def test_wild_parameters():
    src = make()
    for v in (-1e30, 1e30, float("nan")):
        e = Engine()
        for t in range(2):
            e.render(src, t, params(strength=v, coverage=v, softness=v, sensitivity=v, strictness=v, zone=1, zone_x=v, zone_y=v, zone_size=v, zone_distance=v))


def test_cut():
    one, two = make({"a": SPOTS["a"], "b": SPOTS["b"]}), make({"c": (60, 20, 1.0)}, background(W, W, 9))
    e = Engine()
    for t in range(4): e.render(one, t, params())
    out = e.render(two, 4, params())
    assert state(two, out, (60, 20, 1.0)) == "blurred"
    for k in "ab": assert state(two, out, SPOTS[k]) == "kept", "old blur left behind after a cut"


def test_motion_never_exposes():
    e = Engine(); mem, num = setup(); e.set_memory(mem)
    for t in range(24):
        sp = {"a": (-30 + 2.6 * t, 2, 1.0), "b": (30 - 2.6 * t, 0, 1.6), "c": (55, -25 + t, 1.2)}   # a and b cross
        src = make(sp); out = e.render(src, t, params(faces=names(num, "a")))
        st = states(src, out, sp)
        assert st["a"] == "kept" and st["c"] == "blurred", (t, st)
        if abs(sp["a"][0] - sp["b"][0]) > 22: assert st["b"] == "blurred", (t, st)


def test_blur_is_not_recoverable():
    src = (make() / 255).astype(np.float32)     # float: 8-bit output adds dither, which is not detail
    clear = {k: fb_crop(src, v) for k, v in SPOTS.items()}
    out = Engine().render(src, 0, params(strength=0))
    for k, v in SPOTS.items():
        f = np.abs(np.fft.fft2(fb_crop(out, v) - fb_crop(out, v).mean())); g = np.abs(np.fft.fft2(clear[k] - clear[k].mean()))
        n = f.shape[0]; fy = np.abs(np.fft.fftfreq(n))[:, None]; fx = np.abs(np.fft.fftfreq(n))[None]
        hi = np.hypot(fx, fy) > 6 / n           # above 6 cycles per crop: features are gone, not just dimmed
        assert f[hi].sum() < .08 * g[hi].sum(), (k, f[hi].sum() / g[hi].sum())


def fb_crop(img, spot):
    a = img[box(img, spot, 0, .3)].astype(np.float64).mean(-1); n = min(a.shape)
    w = np.hanning(n); return a[:n, :n] * w[:, None] * w[None]


def test_threads_agree():
    src = make(); ref = Engine().render(src, 0, params()); l = fb.lib(); p1 = C.c_void_p(l.t_pool(1)); old, fb._pool = fb._pool, p1
    try: out = Engine().render(src, 0, params())
    finally: fb._pool = old; l.t_pool_free(p1)
    assert np.array_equal(ref, out)


def test_portable_kernels():
    if os.environ.get("FB_FORCE_BASE"): return
    r = subprocess.run([sys.executable, os.path.abspath(__file__), "first_frame", "keep_and_only", "formats"], env=dict(os.environ, FB_FORCE_BASE="1"),
                       capture_output=True, text=True)
    assert r.returncode == 0, r.stdout + r.stderr


if __name__ == "__main__":
    _E = Engine(); bad = 0; pick = sys.argv[1:]
    for n, f in list(globals().items()):
        if not n.startswith("test_") or (pick and not any(p in n for p in pick)): continue
        t0 = time.time()
        try: f(); print(f"ok    {n[5:]} ({time.time() - t0:.1f} s)", flush=True)
        except AssertionError as x: bad += 1; print(f"FAIL  {n[5:]}: {x}", flush=True)
    sys.exit(bad != 0)
