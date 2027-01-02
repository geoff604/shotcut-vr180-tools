/* test_lut3d_core.c - unit tests for lut3d_core.h (MIT License). Writes temporary files to the current folder. */
#include "../lut3d_core.h"

static int fails;
#define CHECK(c) do { if (!(c)) { printf("FAIL line %d: %s\n", __LINE__, #c); ++fails; } } while (0)
#define TMP "test_lut3d_tmp.cube"

static void put(const char *path, const char *text) {
    FILE *f = fopen(path, "wb");
    if (!f) { perror(path); exit(1); }
    fputs(text, f);
    fclose(f);
}

static LutError load_text(const char *text) {
    put(TMP, text);
    Lut *l = lut_load(TMP);
    LutError e = l->error;
    l->refs = 1;
    lut_unref(l);
    return e;
}

/* kind 0: identity, 1: inverted, 2: red and blue swapped */
static void make(const char *path, int n, int kind, const char *head) {
    FILE *f = fopen(path, "wb");
    if (!f) { perror(path); exit(1); }
    fprintf(f, "%sLUT_3D_SIZE %d\r\n", head, n);
    for (int b = 0; b < n; ++b) for (int g = 0; g < n; ++g) for (int r = 0; r < n; ++r) {
        double v[3] = {r / (n - 1.0), g / (n - 1.0), b / (n - 1.0)};
        if (kind == 1) for (int c = 0; c < 3; ++c) v[c] = 1 - v[c];
        if (kind == 2) { double x = v[0]; v[0] = v[2]; v[2] = x; }
        fprintf(f, "%.7f %.7f %.7f\r\n", v[0], v[1], v[2]);
    }
    fclose(f);
}

static void test_parser(void) {
#define BODY "0 0 0\n1 0 0\n0 1 0\n1 1 0\n0 0 1\n1 0 1\n0 1 1\n1 1 1\n"
    CHECK(load_text("LUT_3D_SIZE 2\n" BODY) == LUT_OK);
    CHECK(load_text("\xEF\xBB\xBFTITLE \"x\"\n# c\n\nLUT_3D_SIZE 2\nLUT_3D_INPUT_RANGE 0 1\n" BODY) == LUT_OK);
    CHECK(load_text("LUT_3D_SIZE 2\n-1e-2 +.5 1.5E0\n1 0 0\n0 1 0\n1 1 0\n0 0 1\n1 0 1\n0 1 1\n1 1 1") == LUT_OK);
    CHECK(load_text("") == LUT_ERR_FORMAT);
    CHECK(load_text("hello\n") == LUT_ERR_FORMAT);
    CHECK(load_text(BODY) == LUT_ERR_FORMAT);                                   /* no size */
    CHECK(load_text("LUT_3D_SIZE 2\n0 0 0\n") == LUT_ERR_FORMAT);               /* too short */
    CHECK(load_text("LUT_3D_SIZE 2\n" BODY "1 1 1\n") == LUT_ERR_FORMAT);       /* too long */
    CHECK(load_text("LUT_3D_SIZE 2\nLUT_3D_SIZE 3\n" BODY) == LUT_ERR_FORMAT);
    CHECK(load_text("LUT_3D_SIZE 1\n0 0 0\n") == LUT_ERR_FORMAT);
    CHECK(load_text("LUT_3D_SIZE 100000\n") == LUT_ERR_FORMAT);
    CHECK(load_text("LUT_3D_SIZE 2\nDOMAIN_MAX 0 0 0\n" BODY) == LUT_ERR_FORMAT);
    CHECK(load_text("LUT_3D_SIZE 2\n0 0\n") == LUT_ERR_FORMAT);
    CHECK(load_text("LUT_3D_SIZE 2\n0,5 0 0\n") == LUT_ERR_FORMAT);
    CHECK(load_text("LUT_3D_SIZE 2\n0 nan 0\n") == LUT_ERR_FORMAT);
    CHECK(load_text("LUT_1D_SIZE 2\n0 0 0\n1 1 1\n") == LUT_ERR_FORMAT);
    char p[32];
    CHECK(lut_clean_path(" \"C:\\a b.cube\" \n", p, sizeof p) && !strcmp(p, "C:\\a b.cube"));
    CHECK(lut_clean_path("/a.cube", p, sizeof p) && !strcmp(p, "/a.cube"));
    CHECK(!lut_clean_path("  ", p, sizeof p) && !lut_clean_path("\"\"", p, sizeof p));
    CHECK(!lut_clean_path("a path that does not fit in 32 bytes", p, sizeof p));
}

static void test_pixels(void) {
    for (int n = 2; n <= 33; n += 31) {
        make(TMP, n, 0, "");
        Lut *l = lut_load(TMP);
        CHECK(l->error == LUT_OK);
        int bad = 0;
        for (int v = 0; v < 65536; ++v) {
            uint16_t s[4] = {(uint16_t)v, (uint16_t)(65535 - v), (uint16_t)(v * 7), 123}, d[4];
            lut_row(l, s, d, 1, 4, 16, 1.0f);
            for (int c = 0; c < 3; ++c) bad += abs(d[c] - s[c]) > 1;
            bad += d[3] != 123;
            uint8_t a[3] = {(uint8_t)v, (uint8_t)(v >> 8), (uint8_t)(v * 3)}, b[3];
            lut_row(l, a, b, 1, 3, 8, 1.0f);
            bad += memcmp(a, b, 3) != 0;
        }
        CHECK(!bad);
        l->refs = 1; lut_unref(l);
    }
    make(TMP, 5, 1, "");
    Lut *l = lut_load(TMP);
    uint8_t s[8] = {0, 100, 255, 7, 10, 20, 30, 40}, d[8];
    lut_row(l, s, d, 2, 4, 8, 1.0f);
    CHECK(d[0] == 255 && d[1] == 155 && d[2] == 0 && d[3] == 7 && d[7] == 40);
    lut_row(l, s, d, 2, 4, 8, 0.0f);
    CHECK(!memcmp(s, d, 8));
    lut_row(l, s, d, 1, 4, 8, 0.25f);
    CHECK(d[0] == 64 && d[1] == 114 && d[2] == 191);
    memcpy(d, s, 8);
    lut_row(l, d, d, 2, 4, 8, 1.0f);                                            /* in place */
    CHECK(d[0] == 255 && d[4] == 245);
    float f[4] = {NAN, -5.0f, 9.0f, 0.5f}, o[4];
    lut_row(l, f, o, 1, 4, 32, 1.0f);
    CHECK(o[1] < 1.01f && o[1] > 0.99f && fabsf(o[2]) < 0.01f && o[3] == 0.5f);
    l->refs = 1; lut_unref(l);

    make(TMP, 4, 2, "");                                                        /* red must be the fastest index */
    l = lut_load(TMP);
    uint8_t q[3] = {200, 100, 50}, r[3];
    lut_row(l, q, r, 1, 3, 8, 1.0f);
    CHECK(r[0] == 50 && r[1] == 100 && r[2] == 200);
    l->refs = 1; lut_unref(l);

    make(TMP, 3, 0, "DOMAIN_MIN 0 0 0\nDOMAIN_MAX 2 2 2\n");                    /* input 0..2 becomes 0..1 */
    l = lut_load(TMP);
    float g[3] = {1.0f, 2.0f, 0.5f}, h[3];
    lut_row(l, g, h, 1, 3, 32, 1.0f);
    CHECK(fabsf(h[0] - 0.5f) < 1e-5f && fabsf(h[1] - 1.0f) < 1e-5f && fabsf(h[2] - 0.25f) < 1e-5f);
    l->refs = 1; lut_unref(l);
}

static void test_cache(void) {
    make(TMP, 2, 0, "");
    Lut *a = lut_acquire(TMP), *b = lut_acquire(TMP);
    CHECK(a == b && a->refs == 3);
    lut_release(b);
    make(TMP, 3, 0, "");                                                        /* an edited file is loaded again */
    b = lut_acquire(TMP);
    CHECK(b != a && b->n == 3 && a->n == 2 && a->refs == 1);                    /* the old one stays valid while in use */
    lut_release(a);
    for (int i = 0; i < 3 * LUT_CACHE_N; ++i) {
        char name[32];
        snprintf(name, sizeof name, "missing_%d.cube", i);
        Lut *m = lut_acquire(name);
        CHECK(m && m->error == LUT_ERR_OPEN && m->refs == 2);
        lut_release(m);
    }
    CHECK(b->refs == 1 && b->rgb[3] == 0.5f);                                   /* pushed out of the cache, still valid */
    lut_release(b);
    lut_cache_clear();
    for (int i = 0; i < LUT_CACHE_N; ++i) CHECK(!g_lut_cache[i].lut && !g_lut_cache[i].path);
}

int main(void) {
    test_parser();
    test_pixels();
    test_cache();
    remove(TMP);
    printf(fails ? "%d checks failed\n" : "All LUT tests passed\n", fails);
    return fails != 0;
}
