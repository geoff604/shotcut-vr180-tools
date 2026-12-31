"""ctypes bindings to the engine test library, and a synthetic VR180 scene renderer."""
import ctypes as C
import os
import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))


class Params(C.Structure):
    _fields_ = [("view", C.c_int), ("mode", C.c_int), ("layout", C.c_int), ("detail", C.c_int), ("faces", C.c_char_p),
                ("strength", C.c_float), ("coverage", C.c_float), ("softness", C.c_float), ("sensitivity", C.c_float),
                ("strictness", C.c_float), ("hold", C.c_int), ("zone", C.c_int), ("zone_x", C.c_float),
                ("zone_y", C.c_float), ("zone_size", C.c_float), ("zone_distance", C.c_float)]


class Info(C.Structure):
    _fields_ = [(n, C.c_float) for n in "lon lat disparity w h roll score similarity".split()] + \
               [(n, C.c_int) for n in "track person blurred label".split()]


class Stats(C.Structure):
    _fields_ = [(n, C.c_double) for n in "prepare detect track identify render".split()] + \
               [("faces", C.c_int), ("embeddings", C.c_int)]


def params(**k):
    d = dict(view=0, mode=0, layout=0, detail=1, faces=b"", strength=50, coverage=1.35, softness=.4, sensitivity=50,
             strictness=50, hold=20, zone=0, zone_x=50, zone_y=50, zone_size=20, zone_distance=2)
    d.update(k)
    return Params(**d)


_lib = _pool = None


def lib(threads=None):
    global _lib, _pool
    if _lib is None:
        _lib = C.CDLL(os.environ.get("FB_TEST_LIB", os.path.join(HERE, "..", "build", "tests", "fbtest.dll" if os.name == "nt" else "libfbtest.so")))
        for f in ("t_pool", "t_new"): getattr(_lib, f).restype = C.c_void_p
        _lib.t_get_memory.restype = C.c_char_p
        _pool = C.c_void_p(_lib.t_pool(threads or int(os.environ.get("FB_THREADS", min(os.cpu_count(), 16)))))
    return _lib


class Engine:
    def __init__(self):
        self.l = lib(); self.e = C.c_void_p(self.l.t_new())

    def __del__(self):
        self.l.t_free(self.e)

    def render(self, img, t, p, out=None):
        img = np.ascontiguousarray(img)
        out = np.empty_like(img) if out is None else out
        h, w, nc = img.shape
        rc = self.l.t_render(self.e, _pool, img.ctypes.data_as(C.c_void_p), out.ctypes.data_as(C.c_void_p), w, h, nc,
                             img.dtype.itemsize * 8, C.c_double(t), C.byref(p))
        assert rc == 0, rc
        return out

    def faces(self):
        a = (Info * 256)()
        return list(a[:self.l.t_faces(self.e, a, 256)])

    def stats(self):
        s = Stats(); self.l.t_stats(self.e, C.byref(s)); return s

    def set_memory(self, s): self.l.t_set_memory(self.e, s)

    def memory(self):
        c = C.c_int(); return self.l.t_get_memory(self.e, C.byref(c)), c.value


def embed(rgb):
    o = np.empty(128, np.float32)
    lib().t_embed(np.ascontiguousarray(rgb, np.uint8).ctypes.data_as(C.c_void_p), o.ctypes.data_as(C.c_void_p))
    return o


# ---- synthetic scene ----

def background(eye_w, h, seed=0):
    """Smooth coloured clutter at infinity (identical in both eyes)."""
    r = np.random.default_rng(seed)
    out = np.zeros((h, eye_w, 3), np.float32) + 110
    for n, amp in ((6, 45), (24, 25), (96, 14)):
        g = r.normal(0, amp, (n + 1, n + 1, 3)).astype(np.float32)
        y = np.linspace(0, n - 1e-3, h); x = np.linspace(0, n - 1e-3, eye_w)
        yi, xi = y.astype(int), x.astype(int)
        fy, fx = (y - yi)[:, None, None].astype(np.float32), (x - xi)[None, :, None].astype(np.float32)
        a = g[yi] * (1 - fy) + g[yi + 1] * fy
        out += a[:, xi] * (1 - fx) + a[:, xi + 1] * fx
    return np.clip(out, 0, 255).astype(np.uint8)


def draw_billboard(eye_img, photo, pos, width, roll=0., eye_x=0.):
    """Ray-traces a photo (h, w, 3) of the given width in metres, facing the viewer, into one equirect eye."""
    H, W = eye_img.shape[:2]
    pos = np.asarray(pos, float); d = np.linalg.norm(pos)
    f = pos / d
    right = np.cross([0, 1, 0], f); right /= np.linalg.norm(right); up = np.cross(f, right)
    c, s = np.cos(roll), np.sin(roll)
    right, up = right * c - up * s, right * s + up * c
    ph, pw = photo.shape[:2]; height = width * ph / pw
    q = pos - [eye_x, 0, 0]; dist = np.linalg.norm(q)
    lat0, lon0 = np.arcsin(q[1] / dist), np.arctan2(q[0], q[2])
    rad = np.arctan(np.hypot(width, height) / 2 / dist) * 1.05
    y0 = int(max(0, (0.5 - (lat0 + rad) / np.pi) * H)); y1 = int(min(H, (0.5 - (lat0 - rad) / np.pi) * H + 1))
    top = min(abs(lat0) + rad, 1.5)
    dl = np.arcsin(min(1, np.sin(rad) / np.cos(lat0))) if top < 1.5 else np.pi
    x0 = int(max(0, (0.5 + (lon0 - dl) / np.pi) * W)); x1 = int(min(W, (0.5 + (lon0 + dl) / np.pi) * W + 1))
    if y1 <= y0 or x1 <= x0: return
    lat = (0.5 - (np.arange(y0, y1) + .5) / H) * np.pi; lon = ((np.arange(x0, x1) + .5) / W - .5) * np.pi
    cl = np.cos(lat)[:, None]
    D = np.stack([cl * np.sin(lon), np.broadcast_to(np.sin(lat)[:, None], (len(lat), len(lon))), cl * np.cos(lon)], -1)
    den = D @ f; t = np.where(den > 1e-3, (q @ f) / np.maximum(den, 1e-3), 0)[..., None]
    P = t * D - q
    u = (P @ right / width + .5) * pw - .5; v = (.5 - P @ up / height) * ph - .5
    ok = (den > 1e-3) & (u >= 0) & (u < pw - 1) & (v >= 0) & (v < ph - 1)
    ui, vi = u[ok].astype(int), v[ok].astype(int); fu, fv = (u[ok] - ui)[:, None], (v[ok] - vi)[:, None]
    p = photo.astype(np.float32)
    px = (p[vi, ui] * (1 - fu) + p[vi, ui + 1] * fu) * (1 - fv) + (p[vi + 1, ui] * (1 - fu) + p[vi + 1, ui + 1] * fu) * fv
    eye_img[y0:y1, x0:x1][ok] = px.astype(np.uint8)


def direction(yaw, pitch, dist):
    y, p = np.radians(yaw), np.radians(pitch)
    return np.array([np.cos(p) * np.sin(y), np.sin(p), np.cos(p) * np.cos(y)]) * dist


def scene(eye_w, bg, people, ipd=.064):
    """people: list of (photo, position, width_m, roll). Returns an SBS frame, far people first."""
    eyes = []
    for e in (-.5, .5):
        im = bg.copy()
        for photo, pos, width, roll in sorted(people, key=lambda q: -np.linalg.norm(q[1])):
            draw_billboard(im, photo, pos, width, roll, e * ipd)
        eyes.append(im)
    return np.concatenate(eyes, 1)
