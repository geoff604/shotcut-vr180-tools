/*
 * identity.c - who is who: face embeddings and the face memory (MIT License)
 *
 * Face numbers must mean the same person while scrubbing, after reopening the
 * project, and in Shotcut's separate export process. They are therefore tied to
 * recognition embeddings that are stored as text in a filter parameter.
 */
#include "internal.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Standard ArcFace/SFace landmark positions in a 112x112 crop. */
static const float kTemplate[5][2] = {
    {38.2946f, 51.6963f}, {73.5318f, 51.5014f}, {56.0252f, 71.7366f}, {41.5493f, 92.3655f}, {70.7299f, 92.2041f}};

/* Least-squares similarity from template pixels to the face's tangent plane. */
static float fit(const EyeFace *f, float *ar, float *ai, float *br, float *bi) {
    float zx = 0, zy = 0, wx = 0, wy = 0, nr = 0, ni = 0, d = 0, err = 0;
    for (int k = 0; k < 5; ++k) {
        zx += kTemplate[k][0] * 0.2f; zy -= kTemplate[k][1] * 0.2f;
        wx += f->kp[k][0] * 0.2f;     wy += f->kp[k][1] * 0.2f;
    }
    for (int k = 0; k < 5; ++k) {
        float x = kTemplate[k][0] - zx, y = -kTemplate[k][1] - zy, u = f->kp[k][0] - wx, v = f->kp[k][1] - wy;
        nr += x * u + y * v;
        ni += x * v - y * u;
        d += x * x + y * y;
    }
    *ar = nr / d; *ai = ni / d;
    *br = wx - (*ar * zx - *ai * zy);
    *bi = wy - (*ar * zy + *ai * zx);
    for (int k = 0; k < 5; ++k) {
        float x = kTemplate[k][0], y = -kTemplate[k][1];
        float u = *ar * x - *ai * y + *br - f->kp[k][0], v = *ar * y + *ai * x + *bi - f->kp[k][1];
        err += u * u + v * v;
    }
    float s = sqrtf(*ar * *ar + *ai * *ai);
    return s > 0.0f ? sqrtf(err * 0.2f) / s : 1e9f;     /* rms error in template pixels */
}

static int best_eye(const Face *f) {
    return f->has[1] && (!f->has[0] || f->eye[1].score > f->eye[0].score);
}

float face_quality(const Geom *g, const Face *f) {
    if (!f->has[0] && !f->has[1]) return 0.0f;
    const EyeFace *q = &f->eye[best_eye(f)];
    float ar, ai, br, bi, err = fit(q, &ar, &ai, &br, &bi);
    float px = sqrtf(ar * ar + ai * ai) / g->ky * 112.0f;       /* crop size in source pixels */
    float size = clampf((px - 20.0f) / 40.0f, 0.0f, 1.0f);
    float pose = clampf((11.0f - err) / 6.0f, 0.0f, 1.0f);
    float score = clampf((q->score - 0.45f) / 0.3f, 0.0f, 1.0f);
    return size * pose * score;
}

float face_embed(const FbSface *net, const FbImage *src, const Geom *g, const Face *f,
                 float out[FB_EMBED_DIM], void *scratch) {
    const int e = best_eye(f);
    const EyeFace *q = &f->eye[e];
    float ar, ai, br, bi;
    fit(q, &ar, &ai, &br, &bi);
    /* Crop pixel i samples template coordinate i, while sample_patch uses i + 0.5. */
    PatchMap m = {br - 0.5f * (ar + ai), bi - 0.5f * (ai - ar), ar, ai, ai, -ar};
    float *rgb = malloc(sizeof(float) * 112 * 112 * 3);
    uint8_t *crop = malloc(112 * 112 * 3);
    float quality = 0.0f;
    if (rgb && crop) {
        sample_patch(src, g, e, q->lon, q->lat, &m, 112, rgb,
                     src->depth == 8 ? 1.0f : (src->depth == 16 ? 1.0f / 257.0f : 255.0f));
        for (int i = 0; i < 112 * 112 * 3; ++i) crop[i] = (uint8_t)clampf(rgb[i] + 0.5f, 0.0f, 255.0f);
        fb_sface_run(net, crop, out, scratch);
        quality = face_quality(g, f);
    }
    free(rgb);
    free(crop);
    return quality;
}

/* ---- people ---- */

float person_similarity(const Person *p, const float *e) {
    float best = -1.0f;
    for (int i = 0; i < p->n; ++i) {
        float d = 0.0f, n = 0.0f;
        for (int k = 0; k < FB_EMBED_DIM; ++k) { d += e[k] * p->s[i][k]; n += (float)p->s[i][k] * p->s[i][k]; }
        d /= sqrtf(fmaxf(n, 1.0f));
        if (d > best) best = d;
    }
    return best;
}

void person_add(Person *p, const float *e) {
    if (p->n >= FB_MAX_SAMPLES) return;
    float m = 1e-6f;
    for (int k = 0; k < FB_EMBED_DIM; ++k) m = fmaxf(m, fabsf(e[k]));
    for (int k = 0; k < FB_EMBED_DIM; ++k) p->s[p->n][k] = (int8_t)lrintf(e[k] / m * 127.0f);
    ++p->n;
}

void gallery_reset(Gallery *g) { g->n = 0; g->next = 1; }

/* Text form: FB1.<next>{.p<number>{.s<171 base64url characters>}}
 * It avoids '=' and ';', which MLT would read as keyframes. */
static const char kB64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";

enum { SAMPLE_CHARS = 171 };

static int b64_value(char c) {
    const char *p = c ? strchr(kB64, c) : NULL;
    return p ? (int)(p - kB64) : -1;
}

void gallery_parse(Gallery *g, const char *text) {
    gallery_reset(g);
    if (!text || strncmp(text, "FB1.", 4) != 0) return;
    char *end;
    long next = strtol(text + 4, &end, 10);
    Person *p = NULL;
    while (*end == '.') {
        const char *t = end + 1;
        if (*t == 'p') {
            long num = strtol(t + 1, &end, 10);
            if (g->n >= FB_MAX_PEOPLE || num < 1 || num > 9999) return;
            p = &g->p[g->n++];
            p->number = (int)num;
            p->n = 0;
            if (num >= next) next = num + 1;
        } else if (*t == 's' && p) {
            uint8_t raw[129];
            ++t;
            for (int i = 0; i < SAMPLE_CHARS; ++i) if (b64_value(t[i]) < 0) return;
            for (int i = 0, o = 0; i < SAMPLE_CHARS; i += 4, o += 3) {
                int v[4];
                for (int k = 0; k < 4; ++k) v[k] = i + k < SAMPLE_CHARS ? b64_value(t[i + k]) : 0;
                raw[o] = (uint8_t)(v[0] << 2 | v[1] >> 4);
                raw[o + 1] = (uint8_t)(v[1] << 4 | v[2] >> 2);
                raw[o + 2] = (uint8_t)(v[2] << 6 | v[3]);
            }
            if (p->n < FB_MAX_SAMPLES) memcpy(p->s[p->n++], raw, FB_EMBED_DIM);
            end = (char *)t + SAMPLE_CHARS;
        } else {
            return;
        }
    }
    if (next >= 1 && next <= 10000) g->next = (int)next;
}

char *gallery_format(const Gallery *g) {
    char *s = malloc(32 + (size_t)g->n * (16 + FB_MAX_SAMPLES * (SAMPLE_CHARS + 2)));
    if (!s) return NULL;
    char *o = s + sprintf(s, "FB1.%d", g->next);
    for (int i = 0; i < g->n; ++i) {
        o += sprintf(o, ".p%d", g->p[i].number);
        for (int j = 0; j < g->p[i].n; ++j) {
            uint8_t raw[129] = {0};
            memcpy(raw, g->p[i].s[j], FB_EMBED_DIM);
            *o++ = '.';
            *o++ = 's';
            for (int k = 0, c = 0; k < 129; k += 3) {
                unsigned v = (unsigned)raw[k] << 16 | (unsigned)raw[k + 1] << 8 | raw[k + 2];
                for (int b = 18; b >= 0 && c < SAMPLE_CHARS; b -= 6, ++c) *o++ = kB64[v >> b & 63];
            }
        }
    }
    *o = 0;
    return s;
}
