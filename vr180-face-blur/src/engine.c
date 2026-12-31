/*
 * engine.c - tracking, face selection and per-frame orchestration (MIT License)
 *
 * Safety rule: when anything is uncertain in "blur everyone except" mode, blur. A
 * face stays visible only while recognition positively identifies it.
 *
 * Hosts may deliver frames out of order (parallel export) or jump around
 * (scrubbing), so tracks store observations by frame number and every estimate is
 * a fit over the observations near the requested frame, earlier or later.
 */
#include "internal.h"
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#if defined(_WIN32)
  #define WIN32_LEAN_AND_MEAN
  #include <windows.h>
#else
  #include <sched.h>
  #include <time.h>
#endif

enum { HIST = 32, MAX_TRACKS = 160, SIG_W = 24, SIG_H = 12, MAX_EMBED = 12, CLOSE_UP = 96, MAX_REJECTS = 48, NEVER = INT_MIN / 4 };

typedef struct Obs { int t; float lon, lat, disp, w, h, roll, score; } Obs;

typedef struct Track {
    int id, n;
    Obs o[HIST];
    int patch_ok[2];
    float patch[2][PATCH_N * PATCH_N];
    /* identity */
    int person;                     /* face number shown in setup, 0 = unknown */
    int selected, sel_person;
    float evidence, similarity;
    int embed_t, embeds;
    /* letter for something without a number */
    int label, clear, look_ok;      /* clear: was seen well enough for a number */
    uint8_t look[LOOK_N * LOOK_N];
    /* this frame */
    int face;                       /* matched detection, -1 = none */
    int lost;                       /* frames to the nearest real detection */
    int crowded;
    float quality;
    float sure;                     /* how sure it is a face, when last checked */
    Obs now;                        /* smoothed state */
} Track;

struct FbEngine {
    Geom g;
    Detector *det;
    Renderer *ren;
    Face faces[2 * FB_MAX_FACES];
    int nfaces;
    float sure[2 * FB_MAX_FACES];   /* second opinion per face, see look_again() */
    int check[2 * FB_MAX_FACES], nchecks;
    struct { int t; float lon, lat, h, score; } reject[MAX_REJECTS];    /* recently found not to be faces */
    int nrejects;
    Track tracks[MAX_TRACKS];
    int ntracks, next_id;
    int t;
    uint8_t sig[SIG_W * SIG_H];
    int sig_ok, sig_t;
    Gallery gallery;
    Labels labels;
    char *memory;
    int memory_changed;
    char *faces_text;
    int mode, strict_i, layout, detail;
    float sensitivity;
    void *id_scratch[64];
    /* embedding work list */
    struct { int track; float q; float e[FB_EMBED_DIM]; uint8_t crop[FB_CROP_BYTES]; } job[MAX_EMBED];
    int njobs;
    /* re-checks of known faces: cropped now, embedded next to the following frame's detection */
    struct { int track_id; float q; float e[FB_EMBED_DIM]; uint8_t crop[FB_CROP_BYTES]; } late[MAX_EMBED];
    int nlate;
    const FbImage *src;
    const char *notice;
    FbFaceInfo info[MAX_TRACKS];
    int ninfo;
    FbStats stats;
};

/* ---- shared models ---- */

static FbYunet *g_yunet;
static FbSface *g_sface;
static int g_lock;

void fb_yield(void) {
#if defined(_WIN32)
    Sleep(0);
#else
    sched_yield();
#endif
}

static void lock_models(void) {
    while (__atomic_exchange_n(&g_lock, 1, __ATOMIC_ACQUIRE)) fb_yield();
}
static void unlock_models(void) { __atomic_store_n(&g_lock, 0, __ATOMIC_RELEASE); }

static const FbYunet *yunet(void) {
    lock_models();
    if (!g_yunet) g_yunet = fb_yunet_create();
    const FbYunet *n = g_yunet;
    unlock_models();
    return n;
}

static const FbSface *sface(void) {
    lock_models();
    if (!g_sface) g_sface = fb_sface_create();
    const FbSface *n = g_sface;
    unlock_models();
    return n;
}

void fb_models_release(void) {
    lock_models();
    fb_yunet_free(g_yunet);
    fb_sface_free(g_sface);
    g_yunet = NULL;
    g_sface = NULL;
    unlock_models();
}

double fb_now_ms(void) {
#if defined(_WIN32)
    LARGE_INTEGER a, f;
    QueryPerformanceCounter(&a);
    QueryPerformanceFrequency(&f);
    return 1e3 * (double)a.QuadPart / (double)f.QuadPart;
#else
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec * 1e3 + ts.tv_nsec * 1e-6;
#endif
}

/* ---- stereo pairing ---- */

/* An adult face is about 0.15 m wide and camera lenses about 0.064 m apart, so the
 * width of a face also predicts how far it shifts between the eyes. */
static float expected_disparity(const Geom *g, float lon, float lat, float w) {
    return 0.42f * w * (g->sphere ? fmaxf(cosf(lon), 0.0f) / fmaxf(cosf(lat), 0.15f) : 1.0f);
}

static void fuse(const Geom *g, Face *f, const EyeFace *l, const EyeFace *r) {
    memset(f, 0, sizeof *f);
    const EyeFace *a = l ? l : r;
    if (l) { f->has[0] = 1; f->eye[0] = *l; }
    if (r) { f->has[1] = 1; f->eye[1] = *r; }
    if (l && r) {
        const float wl = l->score, wr = r->score, s = 1.0f / (wl + wr);
        f->disp = l->lon - r->lon;
        f->lon = 0.5f * (l->lon + r->lon);
        f->lat = (l->lat * wl + r->lat * wr) * s;
        f->w = (l->w * wl + r->w * wr) * s;
        f->h = (l->h * wl + r->h * wr) * s;
        f->roll = atan2f(sinf(l->roll) + sinf(r->roll), cosf(l->roll) + cosf(r->roll));
        f->score = 1.0f - (1.0f - l->score) * (1.0f - r->score);
    } else {
        f->lat = a->lat; f->w = a->w; f->h = a->h; f->roll = a->roll; f->score = a->score;
        f->disp = g->eyes == 2 ? expected_disparity(g, a->lon, a->lat, a->w) : 0.0f;
        f->lon = a->lon + (g->eyes == 2 ? (l ? -0.5f : 0.5f) * f->disp : 0.0f);
    }
}

static void pair_eyes(FbEngine *e) {
    const Geom *g = &e->g;
    const EyeFace *l, *r;
    const int nl = detector_faces(e->det, 0, &l), nr = g->eyes == 2 ? detector_faces(e->det, 1, &r) : 0;
    char ul[FB_MAX_FACES] = {0}, ur[FB_MAX_FACES] = {0};
    e->nfaces = 0;
    while (nr) {
        float best = 1.0f;
        int bi = -1, bj = -1;
        for (int i = 0; i < nl; ++i)
            for (int j = 0; j < nr && !ul[i]; ++j) {
                if (ur[j]) continue;
                const float w = 0.5f * (l[i].w + r[j].w), h = 0.5f * (l[i].h + r[j].h);
                const float dv = fabsf(l[i].lat - r[j].lat) / h, ratio = fabsf(logf(l[i].h / r[j].h));
                const float off = fabsf(l[i].lon - r[j].lon - expected_disparity(g, l[i].lon, l[i].lat, w)) / w;
                if (dv > 0.35f || ratio > 0.45f || off > (g->sphere ? 1.0f : 1.6f)) continue;
                const float c = dv + 0.6f * ratio + 0.4f * off;
                if (c < best) { best = c; bi = i; bj = j; }
            }
        if (bi < 0) break;
        ul[bi] = ur[bj] = 1;
        fuse(g, &e->faces[e->nfaces++], &l[bi], &r[bj]);
    }
    for (int i = 0; i < nl; ++i) if (!ul[i]) fuse(g, &e->faces[e->nfaces++], &l[i], NULL);
    for (int j = 0; j < nr; ++j) if (!ur[j]) fuse(g, &e->faces[e->nfaces++], NULL, &r[j]);
}

/* Measures the disparity of each face by image matching: steadier than box
 * positions, and it locates faces that were detected in one eye only. */
static void stereo_task(void *arg, int i, int thread) {
    (void)thread;
    FbEngine *e = arg;
    Face *f = &e->faces[i];
    const int a = f->has[0] ? 0 : 1, both = f->has[0] && f->has[1];
    float patch[PATCH_N * PATCH_N];
    const EyeFace *q = &f->eye[a];
    if (!detector_patch(e->det, a, q->lon, q->lat, q->w, patch)) return;
    const float sign = a ? 1.0f : -1.0f, range = (both ? 0.25f : 0.8f) * q->w;
    float lon = q->lon + sign * f->disp, lat = q->lat;
    float c = detector_search(e->det, 1 - a, patch, q->w, &lon, &lat, -range, range, 0.12f * q->w);
    if (c < (both ? 0.7f : 0.6f)) return;
    f->disp = (lon - q->lon) * sign;
    if (!both) f->lon = 0.5f * (lon + q->lon);
}

/* ---- tracking ---- */

/* Weighted line fit over nearby observations, evaluated at frame t. */
static float fit_at(const Track *k, int t, float sigma, size_t field, float max_ahead) {
    float sw = 0, st = 0, sx = 0, stt = 0, stx = 0;
    for (int i = 0; i < k->n; ++i) {
        const Obs *o = &k->o[i];
        const float d = (float)(o->t - t), x = *(const float *)((const char *)o + field);
        const float w = expf(-0.5f * d * d / (sigma * sigma)) * (o->score > 0.0f ? 1.0f : 0.25f) + 1e-12f;
        sw += w; st += w * d; sx += w * x; stt += w * d * d; stx += w * d * x;
    }
    const float mt = st / sw, mx = sx / sw;
    const float var = stt / sw - mt * mt, cov = stx / sw - mt * mx;
    const float v = cov / (var + 0.15f);                /* mild pull towards standing still */
    return mx + v * clampf(-mt, -max_ahead, max_ahead);
}
#define FIT(k, t, s, f, a) fit_at(k, t, s, offsetof(Obs, f), a)

static int frames_lost(const Track *k, int t) {
    int best = INT_MAX;
    for (int i = 0; i < k->n; ++i)
        if (k->o[i].score > 0.0f && abs(k->o[i].t - t) < best) best = abs(k->o[i].t - t);
    return best;
}

static void add_obs(Track *k, const Obs *o) {
    int at = -1, worst = -1;
    for (int i = 0; i < k->n; ++i) {
        if (k->o[i].t == o->t) { at = i; break; }
        if (abs(k->o[i].t - o->t) > worst) { worst = abs(k->o[i].t - o->t); at = -2 - i; }
    }
    if (at >= 0) k->o[at] = *o;
    else if (k->n < HIST) k->o[k->n++] = *o;
    else k->o[-2 - at] = *o;
}

static void predict(const Track *k, int t, Obs *o) {
    int closest = k->o[0].t;
    for (int i = 1; i < k->n; ++i) if (abs(k->o[i].t - t) < abs(closest - t)) closest = k->o[i].t;
    const float s = 3.0f + 0.5f * abs(closest - t);
    o->t = t;
    o->lon = FIT(k, t, s, lon, 8.0f);
    o->lat = FIT(k, t, s, lat, 8.0f);
    o->disp = FIT(k, t, 2.0f * s, disp, 0.0f);
    o->w = FIT(k, t, s, w, 0.0f);
    o->h = FIT(k, t, s, h, 0.0f);
    o->roll = FIT(k, t, s, roll, 0.0f);
    o->score = 0.0f;
}

static float wrap(float a) { return a > FB_PI ? a - 2 * FB_PI : (a < -FB_PI ? a + 2 * FB_PI : a); }

static void forget_identity(FbEngine *e) {
    e->nlate = 0;
    for (int i = 0; i < e->ntracks; ++i) {
        Track *k = &e->tracks[i];
        k->person = k->selected = k->sel_person = k->embeds = k->label = 0;
        k->evidence = k->similarity = 0.0f;
        k->embed_t = NEVER;
    }
}

static void *id_scratch(FbEngine *e, int thread) {
    if (!e->id_scratch[thread]) {
        const size_t a = fb_sface_scratch(), b = fb_yunet_scratch(CLOSE_UP, CLOSE_UP);
        e->id_scratch[thread] = fb_aligned_alloc(a > b ? a : b);
    }
    return e->id_scratch[thread];
}

/* The detector mistakes some hands, arms and bottles for faces, and does so in both eyes. An upright
 * close-up at three sizes is a good second opinion: real faces score high at most sizes. */
static void look_again(void *arg, int i, int thread) {
    FbEngine *e = arg;
    const int j = e->check[i];
    const Face *f = &e->faces[j];
    const int s = f->has[1] && (!f->has[0] || f->eye[1].score > f->eye[0].score);
    const EyeFace *q = &f->eye[s];
    static const float part[3] = {0.35f, 0.5f, 0.7f};       /* face size in the close-up */
    float best[3] = {0.0f, 0.0f, 0.0f};
    void *mem = id_scratch(e, thread);
    float *rgb = malloc(sizeof(float) * CLOSE_UP * CLOSE_UP * 3);
    uint8_t *img = malloc(CLOSE_UP * CLOSE_UP * 3);
    e->sure[j] = 1.0f;                                       /* out of memory: treat it as a face */
    if (mem && rgb && img) {
        for (int z = 0; z < 3; ++z) {
            const float step = fmaxf(q->w, q->h) / (part[z] * CLOSE_UP), half = 0.5f * CLOSE_UP;
            const float c = cosf(q->roll) * step, n = sinf(q->roll) * step;
            const PatchMap m = {-half * (c + n), half * (c - n), c, n, n, -c};
            sample_patch(e->src, &e->g, s, q->lon, q->lat, &m, CLOSE_UP, rgb,
                         e->src->depth == 8 ? 1.0f : (e->src->depth == 16 ? 1.0f / 257.0f : 255.0f));
            for (int k = 0; k < CLOSE_UP * CLOSE_UP * 3; ++k) img[k] = (uint8_t)clampf(rgb[k] + 0.5f, 0.0f, 255.0f);
            FbDet d[32];
            const int nd = fb_yunet_run(yunet(), img, CLOSE_UP * 3, CLOSE_UP, CLOSE_UP, 0.1f, d, 32, mem);
            for (int k = 0; k < nd; ++k) {
                const float x = d[k].x + 0.5f * d[k].w - half, y = d[k].y + 0.5f * d[k].h - half;
                if (x * x + y * y < 0.25f * half * half) best[z] = fmaxf(best[z], d[k].score);
            }
        }
        const float lo = fminf(best[0], fminf(best[1], best[2])), hi = fmaxf(best[0], fmaxf(best[1], best[2]));
        e->sure[j] = 0.5f * (q->score + best[0] + best[1] + best[2] - lo - hi);
    }
    free(rgb);
    free(img);
}

/* Things that are not faces are found again in every frame: look closely every few frames only. */
static int rejected_lately(const FbEngine *e, const Face *f, int t) {
    for (int i = 0; i < MAX_REJECTS && i < e->nrejects; ++i) {
        float u, v;
        if (abs(e->reject[i].t - t) > 4 || fabsf(logf(e->reject[i].h / f->h)) > 0.25f ||
            fmaxf(f->eye[0].score, f->eye[1].score) > e->reject[i].score + 0.1f) continue;
        to_local(&e->g, e->reject[i].lon, e->reject[i].lat, f->lon, f->lat, &u, &v);
        if (u * u + v * v < 0.04f * f->h * f->h) return 1;
    }
    return 0;
}

static void update_tracks(FbEngine *e, int t, const FbParams *p, FbThreads *th) {
    const Geom *g = &e->g;
    const int keep = p->hold > 8 ? p->hold : 8;
    int m = 0;
    for (int i = 0; i < e->ntracks; ++i)
        if (frames_lost(&e->tracks[i], t) <= keep) {
            if (m != i) e->tracks[m] = e->tracks[i];
            ++m;
        }
    e->ntracks = m;

    Obs pred[MAX_TRACKS];
    int gap[MAX_TRACKS];
    char used[2 * FB_MAX_FACES] = {0};
    for (int i = 0; i < m; ++i) {
        predict(&e->tracks[i], t, &pred[i]);
        gap[i] = frames_lost(&e->tracks[i], t);
        e->tracks[i].face = -1;
    }
    for (;;) {                      /* closest pairs first */
        float best = 1e9f;
        int bi = -1, bj = -1;
        for (int i = 0; i < m; ++i) {
            if (e->tracks[i].face >= 0) continue;
            for (int j = 0; j < e->nfaces; ++j) {
                if (used[j]) continue;
                const Face *f = &e->faces[j];
                float u, v;
                to_local(g, pred[i].lon, pred[i].lat, f->lon, f->lat, &u, &v);
                const float size = 0.5f * (pred[i].h + f->h), d = sqrtf(u * u + v * v) / size;
                const float ratio = fabsf(logf(pred[i].h / f->h));
                if (d > clampf(0.6f + 0.08f * gap[i], 0.0f, 1.3f) || ratio > 0.8f) continue;
                const float c = d + 0.4f * ratio;
                if (c < best) { best = c; bi = i; bj = j; }
            }
        }
        if (bi < 0) break;
        used[bj] = 1;
        e->tracks[bi].face = bj;
    }

    /* Check possible new faces, and tracks for which it matters whether they are clearly a face. */
    const float start = 0.8f - 0.006f * clampf(p->sensitivity, 0.0f, 100.0f);
    e->nchecks = 0;
    for (int j = 0; j < e->nfaces; ++j) {
        e->sure[j] = -1.0f;
        if (!used[j] && 0.5f + 0.5f * fmaxf(e->faces[j].eye[0].score, e->faces[j].eye[1].score) >= start &&
            !rejected_lately(e, &e->faces[j], t)) e->check[e->nchecks++] = j;
    }
    for (int i = 0; i < m; ++i) {
        const Track *k = &e->tracks[i];
        if (k->face >= 0 && !(k->clear && k->person) && (p->view != FB_VIEW_FINAL || e->labels.n) &&
            face_quality(g, &e->faces[k->face]) >= FB_CLEAR_FACE) e->check[e->nchecks++] = k->face;
    }
    th->run(th, look_again, e, e->nchecks);
    for (int i = 0; i < e->nchecks; ++i) {
        const int j = e->check[i], at = e->nrejects % MAX_REJECTS;
        const Face *f = &e->faces[j];
        if (used[j] || e->sure[j] >= start) continue;
        e->reject[at].t = t;
        e->reject[at].lon = f->lon; e->reject[at].lat = f->lat; e->reject[at].h = f->h;
        e->reject[at].score = fmaxf(f->eye[0].score, f->eye[1].score);
        if (++e->nrejects == 2 * MAX_REJECTS) e->nrejects = MAX_REJECTS;
    }
    for (int j = 0; j < e->nfaces && e->ntracks < MAX_TRACKS; ++j) {
        if (used[j] || e->sure[j] < start) continue;
        Track *k = &e->tracks[e->ntracks++];
        memset(k, 0, sizeof *k);
        k->id = ++e->next_id;
        k->face = j;
        k->embed_t = NEVER;
    }

    for (int i = 0; i < e->ntracks; ++i) {
        Track *k = &e->tracks[i];
        Obs o;
        if (k->face >= 0 && e->sure[k->face] >= 0.0f) k->sure = e->sure[k->face];
        if (k->face >= 0) {
            const Face *f = &e->faces[k->face];
            const float roll = k->n ? pred[i].roll + wrap(f->roll - pred[i].roll) : f->roll;
            o = (Obs){t, f->lon, f->lat, f->disp, f->w, f->h, roll, f->score};
            for (int s = 0; s < g->eyes; ++s)
                k->patch_ok[s] = detector_patch(e->det, s, eye_lon(g, f->lon, f->disp, s), f->lat, f->w, k->patch[s]);
        } else {
            /* Not detected: follow the last appearance, or else the motion. */
            o = pred[i];
            float best = 0.55f, lo, la;
            for (int s = 0; s < g->eyes; ++s) {
                if (!k->patch_ok[s]) continue;
                lo = eye_lon(g, o.lon, o.disp, s);
                la = o.lat;
                const float at = lo, r = 0.6f * o.w;
                float c = detector_search(e->det, s, k->patch[s], o.w, &lo, &la, -r, r, r);
                if (c <= best) continue;
                /* Faces look alike at this size: do not latch on to somebody else. */
                int taken = 0;
                for (int j = 0; j < e->nfaces && !taken; ++j) {
                    const Face *f = &e->faces[j];
                    float u, v;
                    if (!used[j] || f->score < 0.6f) continue;
                    to_local(g, o.lon + lo - at, la, f->lon, f->lat, &u, &v);
                    taken = u * u + v * v < 0.36f * f->h * f->h;
                }
                if (!taken) { best = c; pred[i].lon = o.lon + lo - at; pred[i].lat = la; }
            }
            o.lon = pred[i].lon;
            o.lat = pred[i].lat;
        }
        add_obs(k, &o);
        k->lost = k->face >= 0 ? 0 : gap[i];

        /* Smooth without lag, but never drift far from an actual detection. */
        Obs *n = &k->now;
        n->t = t;
        n->score = o.score;
        n->lon = FIT(k, t, 2.5f, lon, 4.0f);
        n->lat = FIT(k, t, 2.5f, lat, 4.0f);
        n->disp = FIT(k, t, 6.0f, disp, 4.0f);
        n->w = fmaxf(FIT(k, t, 5.0f, w, 2.0f), 0.95f * o.w);
        n->h = fmaxf(FIT(k, t, 5.0f, h, 2.0f), 0.95f * o.h);
        n->roll = FIT(k, t, 4.0f, roll, 2.0f);
        float dx = o.lon - n->lon, dy = o.lat - n->lat;
        /* Small residuals are detector noise; larger ones are real motion, so follow them. */
        const float d = sqrtf(dx * dx + dy * dy) / o.w, x = clampf((d - 0.015f) / 0.045f, 0.0f, 1.0f);
        const float follow = x * x * (3.0f - 2.0f * x);
        n->lon += dx * follow;
        n->lat += dy * follow;
        const float dd = o.disp - n->disp, dl = 0.10f * o.w;
        if (fabsf(dd) > dl) n->disp += dd - (dd > 0 ? dl : -dl);
    }
    for (int i = 0; i < e->ntracks; ++i) {
        Track *k = &e->tracks[i];
        k->crowded = 0;
        for (int j = 0; j < e->ntracks && !k->crowded; ++j) {
            const Track *q = &e->tracks[j];
            float u, v;
            if (j == i || fabsf(q->now.lat - k->now.lat) > q->now.h + k->now.h) continue;
            to_local(g, k->now.lon, k->now.lat, q->now.lon, q->now.lat, &u, &v);
            k->crowded = u * u + v * v < 0.8f * 0.8f * (q->now.h + k->now.h) * 0.5f * (q->now.h + k->now.h) * 0.5f;
        }
    }
}

/* A cut to another shot: old tracks say nothing about the new picture. */
static void check_cut(FbEngine *e, int t, const FbImage *src) {
    uint8_t sig[SIG_W * SIG_H];
    int diff = 0;
    for (int y = 0; y < SIG_H; ++y)
        for (int x = 0; x < SIG_W; ++x) {
            unsigned s = 0;
            for (int k = 0; k < 16; ++k) {
                int px = (int)((x + (k % 4 + 0.5f) / 4) * e->g.w / SIG_W), py = (int)((y + (k / 4 + 0.5f) / 4) * e->g.h / SIG_H);
                const char *q = (const char *)src->base + py * src->stride + (ptrdiff_t)px * src->ncomp * (src->depth / 8);
                s += src->depth == 8 ? (uint8_t)q[1] : src->depth == 16 ? ((const uint16_t *)(const void *)q)[1] >> 8
                   : (unsigned)(clampf(((const float *)(const void *)q)[1], 0.0f, 1.0f) * 255.0f);
            }
            sig[y * SIG_W + x] = (uint8_t)(s / 16);
            diff += abs((int)sig[y * SIG_W + x] - e->sig[y * SIG_W + x]);
        }
    if (e->sig_ok && diff > 28 * SIG_W * SIG_H) e->ntracks = e->nrejects = 0;
    memcpy(e->sig, sig, sizeof sig);
    e->sig_ok = 1;
    e->sig_t = t;
}

/* ---- identity ---- */

static int is_selected(const char *s, int number) {
    while (s && *s) {
        char *end;
        long a = strtol(s, &end, 10);
        if (end == s) { ++s; continue; }
        a = labs(a);
        long b = a;
        while (*end == ' ') ++end;
        if (*end == '-') {
            char *e2;
            long c = strtol(end + 1, &e2, 10);
            if (e2 != end + 1) { b = c; end = e2; }
        }
        if (number >= a && number <= b) return 1;
        s = end;
    }
    return 0;
}

static void embed_task(void *arg, int i, int thread) {
    FbEngine *e = arg;
    void *mem = id_scratch(e, thread);
    e->job[i].q = 0.0f;
    if (!mem) return;
    e->job[i].q = face_crop(e->src, &e->g, &e->faces[e->tracks[e->job[i].track].face], e->job[i].crop);
    fb_sface_run(g_sface, e->job[i].crop, e->job[i].e, mem);
}

static void late_task(void *arg, int i, int thread) {
    FbEngine *e = arg;
    void *mem = id_scratch(e, thread);
    if (mem) fb_sface_run(g_sface, e->late[i].crop, e->late[i].e, mem);
    else e->late[i].q = 0.0f;
}

static void remember(FbEngine *e) {
    char *s = labels_append(&e->labels, gallery_format(&e->gallery));
    if (!s) return;
    free(e->memory);
    e->memory = s;
    e->memory_changed = 1;
}

/* Setup view: give every distinct person a number and collect a few varied views. */
static void enroll(FbEngine *e, Track *k, const float *emb, float q) {
    Gallery *g = &e->gallery;
    Person *best = NULL, *own = NULL;
    const int was = k->person;
    float bs = -1.0f, os = -1.0f;
    for (int i = 0; i < g->n; ++i) {
        float s = person_similarity(&g->p[i], emb);
        if (s > bs) { bs = s; best = &g->p[i]; }
        if (g->p[i].number == k->person) { own = &g->p[i]; os = s; }
    }
    if (best && bs >= FB_SAME_PERSON && (!own || own == best || bs > os + 0.1f)) { own = best; os = bs; }
    if (own && os >= 0.25f) {
        k->person = own->number;
        /* Learning a view from a weak match can merge two people for good, and then keeping one of them
         * visible uncovers the other. So a new track must match well; a known one vouches for its face. */
        if (os < 0.6f && (own->number == was || os >= 0.5f) && q > 0.6f && !k->crowded && own->n < FB_MAX_SAMPLES) { person_add(own, emb); remember(e); }
        return;
    }
    if (own && !k->crowded) return;     /* odd angle: trust the track */
    k->person = 0;
    if (q >= FB_CLEAR_FACE && k->sure >= FB_SURE_FACE && g->n < FB_MAX_PEOPLE && g->next < 10000) {
        Person *n = &g->p[g->n++];
        n->number = g->next++;
        n->n = 0;
        person_add(n, emb);
        k->person = n->number;
        remember(e);
    }
}

/* Updates a track's identity from one embedding. */
static void judge(FbEngine *e, Track *k, const float *emb, float q, const FbParams *p) {
    const Gallery *g = &e->gallery;
    const float strict = clampf(p->strictness, 0.0f, 100.0f) * 0.01f;
    const float need = 0.30f + 0.25f * strict - (p->mode == FB_MODE_ONLY ? 0.06f : 0.0f);
    float sel = -1.0f, oth = -1.0f;
    int who = 0;
    if (q < 0.12f) return;
    ++k->embeds;
    if (p->view != FB_VIEW_FINAL) enroll(e, k, emb, q);
    else for (int i = 0; i < g->n && !k->person; ++i)       /* somebody with a number has no letter */
        if (person_similarity(&g->p[i], emb) >= 0.5f) k->person = g->p[i].number;
    for (int i = 0; i < g->n; ++i) {
        const float s = person_similarity(&g->p[i], emb);
        if (is_selected(p->faces, g->p[i].number)) { if (s > sel) { sel = s; who = g->p[i].number; } }
        else if (s > oth) oth = s;
    }
    k->similarity = sel;
    k->evidence = k->selected && !k->crowded ? 0.6f * k->evidence + 0.4f * sel : sel;
    if (sel >= need && sel >= oth) {
        k->selected = 1;
        k->sel_person = who;
    } else if (k->selected && (k->evidence < need - 0.15f || (oth >= need && oth > sel + 0.1f))) {
        k->selected = 0;
    }
}

static void identify(FbEngine *e, int t, const FbParams *p, FbThreads *th) {
    const Gallery *g = &e->gallery;
    int nsel = 0;
    for (int i = 0; i < g->n; ++i) nsel += is_selected(p->faces, g->p[i].number);
    e->stats.embeddings = e->nlate;
    for (int j = 0; j < e->nlate; ++j)          /* results computed during this frame's detection */
        for (int i = 0; i < e->ntracks; ++i)
            if (e->tracks[i].id == e->late[j].track_id) judge(e, &e->tracks[i], e->late[j].e, e->late[j].q, p);
    e->nlate = 0;
    const int everyone = p->view != FB_VIEW_FINAL || nsel;
    int letters = 0;
    for (int i = 0; i < e->ntracks; ++i) letters |= label_listed(e->faces_text, e->tracks[i].label);
    if (!(everyone || letters) || !e->ntracks) return;
    if (!sface()) return;

    /* Pick the faces that need (re)checking, best view first. */
    e->njobs = 0;
    float prio[MAX_EMBED];
    for (int i = 0; i < e->ntracks; ++i) {
        Track *k = &e->tracks[i];
        k->quality = 0.0f;
        if (k->face < 0 || !(everyone || label_listed(e->faces_text, k->label))) continue;
        k->quality = face_quality(&e->g, &e->faces[k->face]);
        if (k->quality < 0.12f) continue;
        const int wait = k->crowded ? 1 : k->selected ? 4 : k->embeds < 6 ? 2 : 8;
        const int unnamed = p->view != FB_VIEW_FINAL && !k->person;
        if (abs(t - k->embed_t) < wait && !unnamed) continue;
        if (k->embeds && !k->crowded && !unnamed) {
            if (e->nlate < MAX_EMBED) {
                e->late[e->nlate].track_id = k->id;
                e->late[e->nlate].q = face_crop(e->src, &e->g, &e->faces[k->face], e->late[e->nlate].crop);
                ++e->nlate;
                k->embed_t = t;
            }
            continue;
        }
        float pr = k->quality + (k->selected ? 3.0f : 0.0f) + (k->embeds == 0 ? 2.0f : 0.0f) +
                   0.05f * clampf((float)abs(t - k->embed_t), 0.0f, 100.0f);
        if (e->njobs == MAX_EMBED && prio[MAX_EMBED - 1] >= pr) continue;
        int at = e->njobs < MAX_EMBED ? e->njobs++ : MAX_EMBED - 1;
        while (at > 0 && prio[at - 1] < pr) { prio[at] = prio[at - 1]; e->job[at].track = e->job[at - 1].track; --at; }
        prio[at] = pr;
        e->job[at].track = i;
    }
    for (int j = 0; j < e->njobs; ++j) e->tracks[e->job[j].track].embed_t = t;
    th->run(th, embed_task, e, e->njobs);
    e->stats.embeddings += e->njobs;

    for (int j = 0; j < e->njobs; ++j) judge(e, &e->tracks[e->job[j].track], e->job[j].e, e->job[j].q, p);
    /* One person cannot be in two places: the better match wins. */
    for (int i = 0; i < e->ntracks; ++i)
        for (int j = 0; j < e->ntracks; ++j) {
            Track *a = &e->tracks[i], *b = &e->tracks[j];
            if (i != j && a->selected && b->selected && a->sel_person == b->sel_person &&
                p->mode == FB_MODE_EXCEPT && a->face >= 0 && b->face >= 0 && a->evidence < b->evidence)
                a->selected = 0;
        }
}

static int can_have_label(const FbEngine *e, const Track *k, int except, int t, Mark *q) {
    if (k->face < 0 || !k->look_ok || (except && (k->clear || k->person))) return 0;
    const Face *f = &e->faces[k->face];
    *q = (Mark){.t = t, .lon = f->lon, .lat = f->lat, .h = f->h};
    memcpy(q->look, k->look, sizeof q->look);
    return 1;
}

/* Letters for what has no number. In "everyone except" mode a letter must never uncover a clear
 * face, so it is dropped when one is seen or when the look changes abruptly. */
static void label_tracks(FbEngine *e, int t, const FbParams *p) {
    const int except = p->mode == FB_MODE_EXCEPT, setup = p->view != FB_VIEW_FINAL;
    uint8_t taken[FB_MAX_LABEL + 1] = {0};
    static const uint8_t none[FB_MAX_LABEL + 1];
    int changed = 0, before[MAX_TRACKS];
    if (!setup && !e->labels.n) return;
    for (int i = 0; i < e->ntracks; ++i) {
        Track *k = &e->tracks[i];
        if (k->face < 0) continue;
        k->quality = face_quality(&e->g, &e->faces[k->face]);
        if (k->quality >= FB_CLEAR_FACE && k->sure >= FB_SURE_FACE) k->clear = 1;
        const int had = k->look_ok, s = k->patch_ok[0] ? 0 : 1;
        uint8_t look[LOOK_N * LOOK_N];
        k->look_ok = k->patch_ok[s];
        if (k->look_ok) look_from_patch(k->patch[s], look);
        if (except && (k->clear || k->person || !k->look_ok || (had && look_similarity(look, k->look) < 0.4f))) k->label = 0;
        if (k->look_ok) memcpy(k->look, look, sizeof look);
    }
    /* The choice must not depend on which letters are listed: the final video has to follow the
     * Setup view. Repeat what was recorded for this very frame, then the closest pairs of track
     * and trail go first. */
    if (!setup) {
        int id[MAX_TRACKS];
        for (int i = 0; i < e->ntracks; ++i) {
            Mark q;
            id[i] = can_have_label(e, &e->tracks[i], except, t, &q) ? labels_recorded(&e->g, &e->labels, &q) : -1;
        }
        for (int i = 0; i < e->ntracks; ++i)
            for (int j = 0; j < e->ntracks; ++j)
                if (id[j] >= 0 && (i == j || (id[j] && e->tracks[i].label == id[j]))) e->tracks[i].label = 0;
        for (int i = 0; i < e->ntracks; ++i) if (id[i] > 0) e->tracks[i].label = id[i];
    }
    for (int i = 0; i < e->ntracks; ++i) { before[i] = e->tracks[i].label; taken[before[i]] = 1; }
    taken[0] = 0;
    for (;;) {
        float best = 1e8f, d;
        Track *to = NULL;
        int id = 0;
        for (int i = 0; i < e->ntracks; ++i) {
            Track *k = &e->tracks[i];
            Mark q;
            if (k->label || !can_have_label(e, k, except, t, &q)) continue;
            const int l = labels_find(&e->g, &e->labels, &q, taken, &d);
            if (l && d < best) { best = d; to = k; id = l; }
        }
        if (!to) break;
        to->label = id;
        taken[id] = 1;
    }
    for (int i = 0; setup && i < e->ntracks; ++i) {
        Track *k = &e->tracks[i];
        Mark q;
        float d;
        /* In the final video it may not be known that this is somebody with a number. */
        if (except && k->person && !k->clear && can_have_label(e, k, 0, t, &q) && labels_find(&e->g, &e->labels, &q, none, &d))
            labels_mark(&e->g, &e->labels, &q, -1, 1, &changed);
        if (!can_have_label(e, k, except, t, &q)) continue;
        /* A track that runs into another letter's trail shows that both are one thing. */
        const int old = k->label, id = old ? labels_find(&e->g, &e->labels, &q, taken, &d) : 0;
        if (id) {
            const int a = label_listed(e->faces_text, old), b = label_listed(e->faces_text, id);
            const int keep_old = a != b ? a : old < id;
            k->label = keep_old ? old : id;
            labels_merge(&e->labels, keep_old ? id : old, k->label);
            changed = 1;
        }
        if (!k->person || !except) k->label = labels_mark(&e->g, &e->labels, &q, k->label, k->label != before[i], &changed);
        if (k->label) taken[k->label] = 1;
    }
    if (changed) remember(e);
}

/* ---- frame ---- */

static char *copy_text(const char *s) {
    size_t n = strlen(s) + 1;
    char *d = malloc(n);
    if (d) memcpy(d, s, n);
    return d;
}

int fb_engine_render(FbEngine *e, const FbImage *src, const FbImage *dst, double time,
                     const FbParams *p, FbThreads *th) {
    if (!src->base || !dst->base || src->w != dst->w || src->h != dst->h || src->ncomp != dst->ncomp ||
        src->depth != dst->depth || src->ncomp < 3 || src->w < 16 || src->h < 16) return -1;
    const int t = (int)lrint(time);
    const char *list = p->faces ? p->faces : "";
    FbImage aliased = *src;
    void *tmp = NULL;
    int rc = -1;
    double t0 = fb_now_ms(), t1;

    Geom g;
    geom_init(&g, src->w, src->h, clampi(p->layout, 0, FB_LAYOUT_COUNT - 1));
    if (memcmp(&g, &e->g, sizeof g) != 0) {     /* new size or layout: positions are angles, but start clean */
        e->g = g;
        e->ntracks = 0;
        e->sig_ok = 0;
    }
    /* After a jump, faces that are not found again would only leave ghosts. Parallel
     * export delivers frames slightly out of order, which is not a jump. */
    if (abs(t - e->t) > 12) e->ntracks = 0;
    e->t = t;
    if (e->sensitivity != p->sensitivity) e->nrejects = 0;
    e->sensitivity = p->sensitivity;
    if (!e->faces_text || strcmp(e->faces_text, list) != 0 || e->mode != p->mode || e->strict_i != (int)clampf(p->strictness, 0.0f, 100.0f)) {
        free(e->faces_text);
        e->faces_text = copy_text(list);
        e->mode = p->mode;
        e->strict_i = (int)clampf(p->strictness, 0.0f, 100.0f);
        for (int i = 0; i < e->ntracks; ++i) {
            e->tracks[i].selected = 0;
            e->tracks[i].embed_t = NEVER;
            e->tracks[i].embeds = 0;
        }
    }
    e->src = src;
    e->ninfo = 0;
    memset(&e->stats, 0, sizeof e->stats);

    const FbYunet *net = yunet();
    if (!net) return -1;
    if (detector_run(e->det, &g, src, dst, clampi(p->detail, 0, FB_DETAIL_COUNT - 1), net, th, late_task, e, e->nlate, &t1)) return -1;
    e->stats.prepare_ms = t1 - t0; t0 = t1;     /* overlaps with detection and copying, which make up the rest */
    t1 = fb_now_ms(); e->stats.detect_ms = t1 - t0; t0 = t1;

    pair_eyes(e);
    if (g.eyes == 2) th->run(th, stereo_task, e, e->nfaces);
    check_cut(e, t, src);
    update_tracks(e, t, p, th);
    t1 = fb_now_ms(); e->stats.track_ms = t1 - t0; t0 = t1;

    identify(e, t, p, th);
    label_tracks(e, t, p);
    t1 = fb_now_ms(); e->stats.identify_ms = t1 - t0; t0 = t1;

    /* Decide what to blur. */
    BlurFace *bf = calloc((size_t)MAX_TRACKS + 1, sizeof *bf);
    int *which = calloc((size_t)MAX_TRACKS + 1, sizeof *which);
    if (!bf || !which) goto done;
    const float span_x = g.w * g.kx, span_y = g.h * g.ky;
    const float zx = (clampf(p->zone_x, 0, 100) * 0.01f - 0.5f) * span_x;
    const float zy = (0.5f - clampf(p->zone_y, 0, 100) * 0.01f) * span_y;
    const float zr = fmaxf(0.5f * clampf(p->zone_size, 1, 100) * 0.01f * span_y, 0.01f);
    const float za = g.sphere ? 2.0f * tanf(0.5f * fminf(zr, 1.5f)) : zr;
    const float zd = g.eyes == 2 ? 0.064f / fmaxf(p->zone_distance, 0.2f) * (g.sphere ? cosf(zx) / fmaxf(cosf(zy), 0.15f) : 1.0f) : 0.0f;
    const float cover = clampf(p->coverage, 0.8f, 3.0f), soft = clampf(p->softness, 0.02f, 1.5f);
    const float frac = 0.16f + 0.0034f * clampf(p->strength, 0.0f, 100.0f);
    int nblur = 0, nall = 0;
    for (int pass = 0; pass < 2; ++pass)        /* blurred faces first, then the visible ones */
        for (int i = 0; i < e->ntracks; ++i) {
            Track *k = &e->tracks[i];
            if (k->lost > p->hold) continue;
            /* A letter waits for the first recognition, in case this is somebody with a number. */
            const int listed = k->selected || (label_listed(list, k->label) &&
                                               (p->mode == FB_MODE_ONLY || k->embeds || k->quality < 0.12f));
            int blur = p->mode == FB_MODE_EXCEPT ? !listed : listed;
            if (p->zone == FB_ZONE_KEEP) {
                float u, v;
                to_local(&g, zx, zy, k->now.lon, k->now.lat, &u, &v);
                if (u * u + v * v < za * za) blur = 0;
            }
            if (blur == pass) continue;
            const float H = fmaxf(k->now.h, 1.05f * k->now.w), W = fmaxf(k->now.w, 0.75f * H);
            const float grow = 1.0f + clampf(0.015f * k->lost, 0.0f, 0.3f);
            BlurFace *b = &bf[nall];
            b->lon = k->now.lon; b->lat = clampf(k->now.lat, -1.5f, 1.5f); b->disp = k->now.disp; b->roll = k->now.roll;
            b->a = 0.5f * W * cover * grow;
            b->b = 0.5f * H * cover * grow;
            b->alpha = 1.0f;
            b->sigma = frac * W;
            if (blur && k->lost > 0 && p->hold > 0)     /* fade out over the last third */
                b->alpha = clampf(3.0f * (1.0f - (float)k->lost / (p->hold + 1)), 0.0f, 1.0f);
            which[nall++] = i;
            if (blur) nblur = nall;
            FbFaceInfo *q = &e->info[e->ninfo++];
            *q = (FbFaceInfo){k->now.lon, k->now.lat, k->now.disp, W, H, k->now.roll, k->now.score,
                              k->similarity, k->id, k->selected ? k->sel_person : k->person, blur, 0};
            if (!q->person || (!k->selected && listed)) { q->person = 0; q->label = k->label; }
        }
    /* A visible face keeps its own pixels, unless a blurred face is clearly in front of it. */
    for (int i = 0; i < nblur; ++i)
        for (int j = nblur; j < nall && bf[i].ncut < 4; ++j) {
            const Track *k = &e->tracks[which[j]], *q = &e->tracks[which[i]];
            float u, v;
            const int nearer = g.eyes == 2 ? q->now.disp > k->now.disp + 0.08f * k->now.w : q->now.h > 1.1f * k->now.h;
            if (k->face < 0 || (q->now.score > 0.8f && nearer)) continue;
            to_local(&g, bf[j].lon, bf[j].lat, bf[i].lon, bf[i].lat, &u, &v);
            if (u * u + v * v < (bf[i].b + bf[j].b) * (bf[i].b + bf[j].b) * 2.0f) bf[i].cut[bf[i].ncut++] = j;
        }
    for (int j = nblur; j < nall; ++j) { bf[j].a /= cover; bf[j].b /= cover; }
    if (p->zone == FB_ZONE_BLUR) {      /* the manual area goes last; keep cut[] indices valid */
        for (int i = 0; i < nblur; ++i)
            for (int k = 0; k < bf[i].ncut; ++k) ++bf[i].cut[k];
        memmove(bf + nblur + 1, bf + nblur, sizeof *bf * (size_t)(nall - nblur));
        bf[nblur] = (BlurFace){.lon = zx, .lat = clampf(zy, -1.5f, 1.5f), .disp = zd, .a = za, .b = za,
                               .alpha = 1.0f, .sigma = frac * 2.0f * za};
        ++nblur; ++nall;
    }

    if (p->view != FB_VIEW_NUMBERS_NO_BLUR && nblur) {
        if (dst->base == src->base) {   /* in-place hosts: overlapping faces must sample the original */
            size_t row = (size_t)src->w * src->ncomp * (src->depth / 8);
            tmp = malloc(row * src->h);
            if (!tmp) goto done;
            for (int y = 0; y < src->h; ++y) memcpy((char *)tmp + y * row, (const char *)src->base + y * src->stride, row);
            aliased.base = tmp;
            aliased.stride = (ptrdiff_t)row;
        }
        if (renderer_blur(e->ren, &g, &aliased, dst, bf, nblur, soft, th)) goto done;
    }

    if (p->view != FB_VIEW_FINAL) {
        const FbColor red = {1.0f, 0.25f, 0.2f}, green = {0.2f, 1.0f, 0.3f}, amber = {1.0f, 0.75f, 0.1f}, cyan = {0.2f, 0.9f, 1.0f};
        const float min_size = span_y / 60.0f;
        for (int i = 0; i < e->ninfo; ++i) {
            const FbFaceInfo *q = &e->info[i];
            char text[24];
            FbColor c = q->blurred ? red : green;
            if (q->person) snprintf(text, sizeof text, "%d", q->person);
            else if (q->label) { label_name(q->label, text); if (!label_listed(list, q->label)) c = amber; }
            else { snprintf(text, sizeof text, "?"); c = amber; }
            draw_ring(&g, dst, q->lon, q->lat, q->disparity, 0.5f * q->w * cover, 0.5f * q->h * cover, q->roll, c);
            draw_label(&g, dst, q->lon, q->lat + 0.5f * q->h * cover, q->disparity, fmaxf(0.4f * q->h, min_size), text, c);
        }
        if (p->zone != FB_ZONE_OFF) draw_ring(&g, dst, zx, zy, zd, za, za, 0.0f, cyan);
        if (p->view == FB_VIEW_NUMBERS_NO_BLUR)
            draw_label(&g, dst, 0.0f, -0.28f * span_y, 0.03f, 1.6f * min_size, "SETUP VIEW - BLUR IS OFF", amber);
    }
    if (e->notice)
        draw_label(&g, dst, 0.0f, 0.3f * span_y, 0.03f, span_y / 50.0f, e->notice, (FbColor){1.0f, 0.75f, 0.1f});
    e->stats.render_ms = fb_now_ms() - t0;
    e->stats.faces = e->ninfo;
    rc = 0;
done:
    free(bf);
    free(which);
    free(tmp);
    return rc;
}

/* ---- memory and lifetime ---- */

void fb_engine_set_memory(FbEngine *e, const char *text) {
    if (!text) text = "";
    if (!strcmp(text, e->memory ? e->memory : "")) return;
    const int next = e->gallery.next;
    gallery_parse(&e->gallery, text);
    /* Numbers are never reused, so a cleared memory cannot make an old "keep 1"
     * apply to somebody else. */
    if (e->gallery.next < next) e->gallery.next = next;
    const int next_label = e->labels.next;
    labels_parse(&e->labels, text);
    if (e->labels.next < next_label) e->labels.next = next_label;
    if (!*text) remember(e);
    else {
        free(e->memory);
        e->memory = copy_text(text);
    }
    forget_identity(e);
}

const char *fb_engine_get_memory(FbEngine *e, int *changed) {
    if (changed) *changed = e->memory_changed;
    e->memory_changed = 0;
    return e->memory ? e->memory : "";
}

void fb_engine_set_notice(FbEngine *e, const char *text) { e->notice = text; }

int fb_engine_faces(const FbEngine *e, FbFaceInfo *out, int max) {
    int n = e->ninfo < max ? e->ninfo : max;
    memcpy(out, e->info, sizeof *out * (size_t)n);
    return n;
}

const FbStats *fb_engine_stats(const FbEngine *e) { return &e->stats; }

FbEngine *fb_engine_create(void) {
    FbEngine *e = calloc(1, sizeof *e);
    if (!e) return NULL;
    e->det = detector_create();
    e->ren = renderer_create();
    if (!e->det || !e->ren) { fb_engine_free(e); return NULL; }
    gallery_reset(&e->gallery);
    labels_reset(&e->labels);
    return e;
}

void fb_engine_free(FbEngine *e) {
    if (!e) return;
    detector_free(e->det);
    renderer_free(e->ren);
    for (int i = 0; i < 64; ++i) fb_aligned_free(e->id_scratch[i]);
    free(e->memory);
    free(e->faces_text);
    free(e);
}
