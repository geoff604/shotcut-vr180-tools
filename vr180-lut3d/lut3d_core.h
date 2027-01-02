/*
 * lut3d_core.h - .cube loading, LUT cache and tetrahedral interpolation (MIT License)
 *
 * Nothing here allocates per frame. Loaded LUTs are shared by all frames and filters through a
 * small cache with reference counts.
 */
#ifndef LUT3D_CORE_H
#define LUT3D_CORE_H

#include <math.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>

#if defined(_WIN32)
  #ifndef WIN32_LEAN_AND_MEAN
    #define WIN32_LEAN_AND_MEAN
  #endif
  #include <windows.h>
  static SRWLOCK g_lut_lock = SRWLOCK_INIT;
  static void lut_lock(void)   { AcquireSRWLockExclusive(&g_lut_lock); }
  static void lut_unlock(void) { ReleaseSRWLockExclusive(&g_lut_lock); }
#else
  #include <pthread.h>
  static pthread_mutex_t g_lut_lock = PTHREAD_MUTEX_INITIALIZER;
  static void lut_lock(void)   { pthread_mutex_lock(&g_lut_lock); }
  static void lut_unlock(void) { pthread_mutex_unlock(&g_lut_lock); }
#endif

#define LUT_MAX_SIZE 256            /* limit of the .cube format */
#define LUT_MAX_PATH 4096
#define LUT_CACHE_N  4

typedef enum LutError { LUT_OK, LUT_ERR_OPEN, LUT_ERR_FORMAT, LUT_ERR_MEMORY } LutError;

typedef struct Lut {
    int refs;                       /* protected by the cache lock */
    int n;                          /* points per side */
    LutError error;                 /* a failed load is remembered too, so it is not retried for each frame */
    float lo[3], scale[3];          /* input value -> grid position: (v - lo) * scale */
    float *rgb;                     /* n*n*n*3 values, red changes fastest */
} Lut;

/* ---- reading .cube files ---- */

/* Reads a number without using the C locale: in some languages strtod expects a decimal comma. */
static int lut_number(const char **s, double *out) {
    const char *p = *s;
    while (*p == ' ' || *p == '\t') ++p;
    double sign = 1.0, v = 0.0;
    if (*p == '-' || *p == '+') sign = *p++ == '-' ? -1.0 : 1.0;
    int digits = 0, exp10 = 0;
    for (; *p >= '0' && *p <= '9'; ++p, ++digits) v = v * 10.0 + (*p - '0');
    if (*p == '.')
        for (++p; *p >= '0' && *p <= '9'; ++p, ++digits, --exp10) v = v * 10.0 + (*p - '0');
    if (!digits) return 0;
    if (*p == 'e' || *p == 'E') {
        const char *q = p + 1;
        int neg = 0, e = 0;
        if (*q == '-' || *q == '+') neg = *q++ == '-';
        if (*q < '0' || *q > '9') return 0;
        for (; *q >= '0' && *q <= '9'; ++q) if (e < 1000) e = e * 10 + (*q - '0');
        exp10 += neg ? -e : e;
        p = q;
    }
    if (*p && *p != ' ' && *p != '\t' && *p != '\r' && *p != '\n') return 0;
    v = sign * v * pow(10.0, exp10);
    if (!(fabs(v) <= 1e6)) return 0;
    *out = v;
    *s = p;
    return 1;
}

static int lut_numbers(const char *s, double *v, int count) {
    for (int i = 0; i < count; ++i) if (!lut_number(&s, &v[i])) return 0;
    while (*s == ' ' || *s == '\t' || *s == '\r' || *s == '\n') ++s;
    return !*s;
}

/* Returns the text after a keyword, or NULL. */
static const char *lut_keyword(const char *line, const char *word) {
    size_t n = strlen(word);
    return !strncmp(line, word, n) && (line[n] == ' ' || line[n] == '\t') ? line + n : NULL;
}

static LutError lut_read(FILE *f, Lut *l) {
    char line[1024];
    double lo[3] = {0, 0, 0}, hi[3] = {1, 1, 1}, v[3];
    size_t count = 0, total = 0;
    int first = 1;
    while (fgets(line, sizeof line, f)) {
        const char *s = line, *a;
        if (!strchr(line, '\n') && !feof(f)) {          /* overlong line: fine in a comment or title only */
            int c;
            while ((c = fgetc(f)) != EOF && c != '\n') {}
            if (*s != '#' && strncmp(s, "TITLE", 5)) return LUT_ERR_FORMAT;
            continue;
        }
        if (first && !strncmp(s, "\xEF\xBB\xBF", 3)) s += 3;
        first = 0;
        while (*s == ' ' || *s == '\t') ++s;
        if (!*s || *s == '\r' || *s == '\n' || *s == '#' || !strncmp(s, "TITLE", 5)) continue;
        if ((*s >= '0' && *s <= '9') || *s == '-' || *s == '+' || *s == '.') {
            if (count >= total || !lut_numbers(s, v, 3)) return LUT_ERR_FORMAT;
            for (int c = 0; c < 3; ++c) l->rgb[count * 3 + c] = (float)v[c];
            ++count;
        } else if ((a = lut_keyword(s, "LUT_3D_SIZE"))) {
            if (l->rgb || !lut_numbers(a, v, 1) || v[0] < 2 || v[0] > LUT_MAX_SIZE || v[0] != floor(v[0])) return LUT_ERR_FORMAT;
            l->n = (int)v[0];
            total = (size_t)l->n * l->n * l->n;
            l->rgb = malloc(total * 3 * sizeof(float));
            if (!l->rgb) return LUT_ERR_MEMORY;
        } else if ((a = lut_keyword(s, "DOMAIN_MIN"))) {
            if (!lut_numbers(a, lo, 3)) return LUT_ERR_FORMAT;
        } else if ((a = lut_keyword(s, "DOMAIN_MAX"))) {
            if (!lut_numbers(a, hi, 3)) return LUT_ERR_FORMAT;
        } else if ((a = lut_keyword(s, "LUT_3D_INPUT_RANGE"))) {
            if (!lut_numbers(a, v, 2)) return LUT_ERR_FORMAT;
            for (int c = 0; c < 3; ++c) { lo[c] = v[0]; hi[c] = v[1]; }
        } else if (!strncmp(s, "LUT_1D", 6)) {
            return LUT_ERR_FORMAT;
        }                                               /* other keywords are ignored */
    }
    if (ferror(f) || !total || count != total) return LUT_ERR_FORMAT;
    for (int c = 0; c < 3; ++c) {
        if (!(hi[c] - lo[c] > 1e-6)) return LUT_ERR_FORMAT;
        l->lo[c] = (float)lo[c];
        l->scale[c] = (float)((l->n - 1) / (hi[c] - lo[c]));
    }
    return LUT_OK;
}

/* Paths are UTF-8. stamp changes when the file does; it is {-1, -1} if there is no file. */
static void lut_stamp(const char *path, int64_t stamp[2]) {
    stamp[0] = stamp[1] = -1;
#if defined(_WIN32)
    wchar_t w[LUT_MAX_PATH];
    struct _stat64 st;
    if (MultiByteToWideChar(CP_UTF8, 0, path, -1, w, LUT_MAX_PATH) && !_wstat64(w, &st)) {
#else
    struct stat st;
    if (!stat(path, &st)) {
#endif
        stamp[0] = (int64_t)st.st_mtime;
        stamp[1] = (int64_t)st.st_size;
    }
}

static FILE *lut_open(const char *path) {
#if defined(_WIN32)
    wchar_t w[LUT_MAX_PATH];
    return MultiByteToWideChar(CP_UTF8, 0, path, -1, w, LUT_MAX_PATH) ? _wfopen(w, L"rb") : NULL;
#else
    return fopen(path, "rb");
#endif
}

static Lut *lut_load(const char *path) {
    Lut *l = calloc(1, sizeof *l);
    if (!l) return NULL;
    FILE *f = lut_open(path);
    l->error = f ? lut_read(f, l) : LUT_ERR_OPEN;
    if (f) fclose(f);
    if (l->error != LUT_OK) { free(l->rgb); l->rgb = NULL; }
    return l;
}

/* ---- cache ---- */

static struct { char *path; int64_t stamp[2]; Lut *lut; uint64_t used; } g_lut_cache[LUT_CACHE_N];
static uint64_t g_lut_clock;

static void lut_unref(Lut *l) {     /* lock held */
    if (l && !--l->refs) { free(l->rgb); free(l); }
}

/* Returns a shared LUT (check ->error), or NULL if out of memory. Give it back with lut_release. */
static Lut *lut_acquire(const char *path) {
    int64_t stamp[2];
    lut_stamp(path, stamp);
    lut_lock();
    int slot = 0;
    Lut *l = NULL;
    for (int i = 0; i < LUT_CACHE_N; ++i) {
        if (g_lut_cache[i].path && !strcmp(g_lut_cache[i].path, path)) {
            slot = i;
            if (!memcmp(g_lut_cache[i].stamp, stamp, sizeof stamp)) l = g_lut_cache[i].lut;
            break;
        }
        if (g_lut_cache[i].used < g_lut_cache[slot].used) slot = i;
    }
    if (!l) {
        size_t n = strlen(path) + 1;
        char *copy = malloc(n);
        l = copy ? lut_load(path) : NULL;
        if (!l) { free(copy); lut_unlock(); return NULL; }
        memcpy(copy, path, n);
        free(g_lut_cache[slot].path);
        lut_unref(g_lut_cache[slot].lut);
        g_lut_cache[slot].path = copy;
        g_lut_cache[slot].lut = l;
        memcpy(g_lut_cache[slot].stamp, stamp, sizeof stamp);
        l->refs = 1;                /* held by the cache */
        if (l->error != LUT_OK) fprintf(stderr, "[VR180Lut3D] cannot use LUT file (error %d): %s\n", (int)l->error, path);
    }
    g_lut_cache[slot].used = ++g_lut_clock;
    ++l->refs;
    lut_unlock();
    return l;
}

static void lut_release(Lut *l) {
    lut_lock();
    lut_unref(l);
    lut_unlock();
}

static void lut_cache_clear(void) {
    lut_lock();
    for (int i = 0; i < LUT_CACHE_N; ++i) {
        free(g_lut_cache[i].path);
        lut_unref(g_lut_cache[i].lut);
    }
    memset(g_lut_cache, 0, sizeof g_lut_cache);
    lut_unlock();
}

/* Removes spaces and the quotation marks that "Copy as path" in Windows adds. Returns 0 if nothing is left. */
static int lut_clean_path(const char *s, char *out, size_t cap) {
    size_t n;
    while (*s == ' ' || *s == '\t' || *s == '\r' || *s == '\n') ++s;
    for (n = strlen(s); n && strchr(" \t\r\n", s[n - 1]); --n) {}
    if (n >= 2 && (*s == '"' || *s == '\'') && s[n - 1] == *s) { ++s; n -= 2; }
    if (!n || n >= cap) return 0;
    memcpy(out, s, n);
    out[n] = 0;
    return 1;
}

/* ---- pixels ---- */

/* Grid cell and position in it; NaN and values outside the LUT go to its edge. */
static inline int lut_cell(const Lut *l, int c, float v, float *frac) {
    const float top = (float)(l->n - 1);
    float x = (v - l->lo[c]) * l->scale[c];
    x = x > 0.0f ? (x < top ? x : top) : 0.0f;
    int i = (int)x;
    if (i > l->n - 2) i = l->n - 2;
    *frac = x - (float)i;
    return i;
}

/* Tetrahedral interpolation: grey stays exactly on the grey diagonal of the cell. */
static inline void lut_mix(const Lut *l, const int i[3], const float f[3], float out[3]) {
    const ptrdiff_t sr = 3, sg = 3 * (ptrdiff_t)l->n, sb = sg * l->n;
    const float *a = l->rgb + i[0] * sr + i[1] * sg + i[2] * sb, *d = a + sr + sg + sb, *b, *c;
    const float r = f[0], g = f[1], h = f[2];
    float x, y, z;                  /* sorted, x >= y >= z */
    if (r >= g) {
        if (g >= h)      { b = a + sr; c = b + sg; x = r; y = g; z = h; }
        else if (r >= h) { b = a + sr; c = b + sb; x = r; y = h; z = g; }
        else             { b = a + sb; c = b + sr; x = h; y = r; z = g; }
    } else {
        if (h >= g)      { b = a + sb; c = b + sg; x = h; y = g; z = r; }
        else if (h >= r) { b = a + sg; c = b + sb; x = g; y = h; z = r; }
        else             { b = a + sg; c = b + sr; x = g; y = r; z = h; }
    }
    const float wa = 1.0f - x, wb = x - y, wc = y - z;
    for (int k = 0; k < 3; ++k) out[k] = wa * a[k] + wb * b[k] + wc * c[k] + z * d[k];
}

static inline float lut_blend(float in, float graded, float amount) { return in + amount * (graded - in); }

/* One row. depth: 8, 16 or 32 (float). amount: 0 = unchanged, 1 = full LUT. Alpha is copied. src may be dst. */
static void lut_row(const Lut *l, const void *src, void *dst, int w, int ncomp, int depth, float amount) {
    int i[3];
    float f[3], o[3];
#define LUT_ROW(T, MAX, STORE) do {                                                             \
        const T *s = src;                                                                       \
        T *d = dst;                                                                             \
        for (int x = 0; x < w; ++x, s += ncomp, d += ncomp) {                                   \
            const float in[3] = {s[0] * (1.0f / MAX), s[1] * (1.0f / MAX), s[2] * (1.0f / MAX)};\
            for (int c = 0; c < 3; ++c) i[c] = lut_cell(l, c, in[c], &f[c]);                    \
            lut_mix(l, i, f, o);                                                                \
            if (ncomp == 4) d[3] = s[3];                                                        \
            for (int c = 0; c < 3; ++c) { float v = lut_blend(in[c], o[c], amount); STORE; }    \
        }                                                                                       \
    } while (0)
#define LUT_STORE_INT(T, MAX) v = v * MAX + 0.5f; d[c] = (T)(v > 0.0f ? (v < MAX ? v : MAX) : 0.0f)
    if (depth == 8)       LUT_ROW(uint8_t, 255.0f, LUT_STORE_INT(uint8_t, 255.0f));
    else if (depth == 16) LUT_ROW(uint16_t, 65535.0f, LUT_STORE_INT(uint16_t, 65535.0f));
    else                  LUT_ROW(float, 1.0f, d[c] = v);
#undef LUT_STORE_INT
#undef LUT_ROW
}
#endif
