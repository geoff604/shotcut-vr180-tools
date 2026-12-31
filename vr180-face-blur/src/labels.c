/*
 * labels.c - letters for tracked things that cannot be recognized (MIT License)
 *
 * A face that is too unclear for a number, or something that is not a face, gets a letter.
 * Recognition cannot find it again, so a letter is a trail of places in time, each with a
 * thumbnail. The trail is stored after the people in the face memory, which lets a separate
 * export process find the same thing. If in doubt nothing matches, and the letter has no effect.
 */
#include "internal.h"
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { MAX_GAP = 40, CLOSE = 15, STEP = 30, TIME_LIMIT = 100000000 };
static const float LOOK = 0.55f;    /* least thumbnail correlation */

static const char kB64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";

void label_name(int id, char out[4]) {
    char s[4];
    int n = 0;
    for (; id > 0 && n < 3; id = (id - 1) / 26) s[n++] = (char)('A' + (id - 1) % 26);
    *out = 0;
    for (out[n] = 0; n > 0; --n) *out++ = s[n - 1];
}

static int read_name(const char **s) {      /* letters as an id, 0 = not a label */
    int id = 0, n = 0;
    for (; isalpha((unsigned char)**s); ++*s, ++n) if (n < 4) id = id * 26 + toupper((unsigned char)**s) - 'A' + 1;
    return n <= 3 && id <= FB_MAX_LABEL ? id : 0;
}

/* "A, C-E" next to face numbers. */
int label_listed(const char *s, int id) {
    while (id && s && *s) {
        if (!isalpha((unsigned char)*s)) { ++s; continue; }
        const int a = read_name(&s);
        int b = a;
        const char *q = s;
        while (*q == ' ') ++q;
        if (*q == '-') {
            do ++q; while (*q == ' ');
            if (isalpha((unsigned char)*q)) { b = read_name(&q); s = q; }
        }
        if (a && b && id >= a && id <= b) return 1;
    }
    return 0;
}

void look_from_patch(const float *patch, uint8_t *look) {
    float v[LOOK_N * LOOK_N], m = 1e-6f;
    const int k = PATCH_N / LOOK_N;
    for (int y = 0; y < LOOK_N; ++y)
        for (int x = 0; x < LOOK_N; ++x) {
            float s = 0.0f;
            for (int j = 0; j < k; ++j) for (int i = 0; i < k; ++i) s += patch[(y * k + j) * PATCH_N + x * k + i];
            v[y * LOOK_N + x] = s;
            m = fmaxf(m, fabsf(s));
        }
    for (int i = 0; i < LOOK_N * LOOK_N; ++i) look[i] = (uint8_t)lrintf(32.0f + 31.0f * v[i] / m);
}

float look_similarity(const uint8_t *a, const uint8_t *b) {
    float ma = 0, mb = 0, ab = 0, aa = 0, bb = 0;
    const int n = LOOK_N * LOOK_N;
    for (int i = 0; i < n; ++i) { ma += a[i]; mb += b[i]; }
    ma /= n; mb /= n;
    for (int i = 0; i < n; ++i) {
        const float x = a[i] - ma, y = b[i] - mb;
        ab += x * y; aa += x * x; bb += y * y;
    }
    return ab / sqrtf(fmaxf(aa * bb, 1.0f));
}

static float mark_distance(const Geom *g, const Mark *at, const Mark *q) {
    float u, v;
    if (abs(at->t - q->t) > CLOSE) return 1e9f;
    to_local(g, at->lon, at->lat, q->lon, q->lat, &u, &v);
    const float d = sqrtf(u * u + v * v) / (0.5f * (at->h + q->h));
    if (!(d < 0.5f) || fabsf(logf(at->h / q->h)) > 0.5f || look_similarity(at->look, q->look) < LOOK) return 1e9f;
    return d + 0.001f * (float)abs(at->t - q->t);
}

/* Distance of a place from a label's trail in face sizes, or a large number if it does not match. */
static float trail_distance(const Geom *g, const Labels *l, int id, const Mark *q) {
    const Mark *a = NULL, *b = NULL;        /* neighbours in time */
    for (int i = 0; i < l->n; ++i) {
        const Mark *m = &l->m[i];
        if (m->id != id) continue;
        if (m->t <= q->t && (!a || m->t > a->t)) a = m;
        if (m->t >= q->t && (!b || m->t < b->t)) b = m;
    }
    Mark at;
    if (a && b && b->t - a->t <= MAX_GAP) {
        const float f = b->t > a->t ? (float)(q->t - a->t) / (float)(b->t - a->t) : 0.0f;
        at = f < 0.5f ? *a : *b;
        at.lon = a->lon + (b->lon - a->lon) * f;
        at.lat = a->lat + (b->lat - a->lat) * f;
        at.h = a->h + (b->h - a->h) * f;
    } else {
        const Mark *m = !a || (b && b->t - q->t < q->t - a->t) ? b : a;
        if (!m || abs(m->t - q->t) > CLOSE) return 1e9f;
        at = *m;
    }
    at.t = q->t;
    return mark_distance(g, &at, q);
}

/* The label stored for exactly this place and frame, or -1. */
int labels_recorded(const Geom *g, const Labels *l, const Mark *q) {
    float best = 0.1f;
    int id = -1;
    for (int i = 0; i < l->n; ++i) {
        if (l->m[i].t != q->t) continue;
        const float d = mark_distance(g, &l->m[i], q);
        if (d < best) { best = d; id = l->m[i].id; }
    }
    return id;
}

/* Best label for a place, 0 = none. taken: labels in use. Marks with id 0 say that no letter belongs there. */
int labels_find(const Geom *g, const Labels *l, const Mark *q, const uint8_t *taken, float *dist) {
    float best = 1e8f;
    int id = 0;
    uint8_t seen[FB_MAX_LABEL + 1] = {0};
    for (int i = 0; i < l->n; ++i) {
        const int k = l->m[i].id;
        if (seen[k] || taken[k] || abs(l->m[i].t - q->t) > MAX_GAP) continue;
        seen[k] = 1;
        float d;
        if (k) d = trail_distance(g, l, k, q);
        else {                          /* single places, not a trail */
            d = 1e9f;
            for (int j = i; j < l->n; ++j) if (!l->m[j].id) d = fminf(d, mark_distance(g, &l->m[j], q));
        }
        if (d < best) { best = d; id = k; }
    }
    *dist = best;
    return id;
}

/* Adds a place to a label's trail (id 0 = a new label, -1 = no letter here). must: even if the trail
 * passes there already. Returns the label; *changed is set if stored. */
int labels_mark(const Geom *g, Labels *l, const Mark *q, int id, int must, int *changed) {
    if (id < 0) {
        if (l->n >= FB_MAX_MARKS) return 0;
        id = 0;
    } else if (!id) {
        if (l->next > FB_MAX_LABEL || l->n >= FB_MAX_MARKS) return 0;
        id = l->next++;
    } else {
        int gap = TIME_LIMIT;
        for (int i = 0; i < l->n; ++i)
            if (l->m[i].id == id && abs(l->m[i].t - q->t) < gap) gap = abs(l->m[i].t - q->t);
        if (l->n >= FB_MAX_MARKS || (!must && (gap < 4 || (gap < STEP && trail_distance(g, l, id, q) < 0.2f)))) return id;
    }
    l->m[l->n] = *q;
    l->m[l->n++].id = id;
    *changed = 1;
    return id;
}

void labels_merge(Labels *l, int from, int to) {
    for (int i = 0; i < l->n; ++i) if (l->m[i].id == from) l->m[i].id = to;
}

void labels_reset(Labels *l) { l->n = 0; l->next = 1; }

/* Text form, after the people: .n<next>{.o<id>_<time>_<lon>_<lat>_<height>_<thumbnail>}, angles in 1/10000. */
void labels_parse(Labels *l, const char *text) {
    labels_reset(l);
    const char *s = text ? strstr(text, ".n") : NULL;
    if (!s) return;
    char *end;
    long next = strtol(s + 2, &end, 10);
    while (l->n < FB_MAX_MARKS && end[0] == '.' && end[1] == 'o') {
        long v[5];
        const char *c = end + 2;
        for (int i = 0; i < 5; ++i) {
            v[i] = strtol(c, &end, 10);
            if (end == c || *end != '_') goto done;
            c = end + 1;
        }
        Mark m = {.id = (int)v[0], .t = (int)v[1], .lon = v[2] * 1e-4f, .lat = v[3] * 1e-4f, .h = v[4] * 1e-4f};
        if (v[0] < 0 || v[0] > FB_MAX_LABEL || v[1] < -TIME_LIMIT || v[1] > TIME_LIMIT ||
            v[2] < -1000000 || v[2] > 1000000 || v[3] < -1000000 || v[3] > 1000000 || v[4] < 1 || v[4] > 1000000) break;
        for (int i = 0; i < LOOK_N * LOOK_N; ++i) {
            const char *p = c[i] ? strchr(kB64, c[i]) : NULL;
            if (!p) goto done;
            m.look[i] = (uint8_t)(p - kB64);
        }
        end = (char *)c + LOOK_N * LOOK_N;
        l->m[l->n++] = m;
        if (m.id >= next) next = m.id + 1;
    }
done:
    for (int i = 0; i < l->n; ++i) if (l->m[i].id >= next) next = l->m[i].id + 1;
    if (next >= 1 && next <= FB_MAX_LABEL + 1) l->next = (int)next;
}

/* Appends to malloc'ed text; returns the new text (NULL and s freed if out of memory). */
char *labels_append(const Labels *l, char *s) {
    if (!s || l->next == 1) return s;
    const size_t n = strlen(s);
    char *o = malloc(n + 16 + (size_t)l->n * (LOOK_N * LOOK_N + 64));
    if (o) memcpy(o, s, n);
    free(s);
    if (!o) return NULL;
    s = o;
    o += n;
    o += sprintf(o, ".n%d", l->next);
    for (int i = 0; i < l->n; ++i) {
        const Mark *m = &l->m[i];
        o += sprintf(o, ".o%d_%d_%ld_%ld_%ld_", m->id, m->t, lrintf(m->lon * 1e4f), lrintf(m->lat * 1e4f), lrintf(m->h * 1e4f));
        for (int k = 0; k < LOOK_N * LOOK_N; ++k) *o++ = kB64[m->look[k] & 63];
    }
    *o = 0;
    return s;
}
