/* internal.h - types shared by the engine's source files (MIT License) */
#ifndef FB_INTERNAL_H
#define FB_INTERNAL_H
#include "engine.h"
#include "nn.h"
#include <math.h>

#define FB_PI 3.14159265358979f
#define FB_MAX_FACES 128
#define FB_LOW_SCORE 0.25f          /* weakest detection that may continue a track */

/* NaN becomes lo. */
static inline float clampf(float v, float lo, float hi) { return v > lo ? (v < hi ? v : hi) : lo; }
static inline int   clampi(int v, int lo, int hi) { return v < lo ? lo : (v > hi ? hi : v); }

/* ---- geometry ----------------------------------------------------------
 * Positions are (lon, lat) in radians, +lon right, +lat up. Shapes are measured
 * in a stereographic tangent plane (u right, v up) centred on the face, so they
 * stay round in the headset wherever they are on the sphere. Flat layouts use
 * the same units with a plain linear mapping. */
typedef struct Geom {
    int eyes, sphere;
    int x0[2], w, h;                /* eye rectangles; both start at row 0 */
    float kx, ky;                   /* radians per pixel */
} Geom;

void geom_init(Geom *g, int w, int h, int layout);
static inline float geom_lon(const Geom *g, float x) { return (x + 0.5f - 0.5f * g->w) * g->kx; }
static inline float geom_lat(const Geom *g, float y) { return (0.5f * g->h - y - 0.5f) * g->ky; }
static inline float geom_x(const Geom *g, float lon) { return lon / g->kx + 0.5f * g->w - 0.5f; }
static inline float geom_y(const Geom *g, float lat) { return 0.5f * g->h - lat / g->ky - 0.5f; }
void to_local(const Geom *g, float lon0, float lat0, float lon, float lat, float *u, float *v);
void from_local(const Geom *g, float lon0, float lat0, float u, float v, float *lon, float *lat);

double fb_now_ms(void);
void   fb_yield(void);              /* gives the rest of the time slice to another thread */

/* ---- detection --------------------------------------------------------- */
typedef struct EyeFace {            /* one detection in one eye */
    float lon, lat, w, h, roll, score;
    float kp[5][2];                 /* landmarks in the local plane */
} EyeFace;

typedef struct Face {               /* fused over both eyes */
    float lon, lat, disp;           /* cyclopean position; disp = lon_left - lon_right */
    float w, h, roll, score;        /* score combines both eyes */
    int   has[2];
    EyeFace eye[2];
} Face;

static inline float eye_lon(const Geom *g, float lon, float disp, int eye) {
    return g->eyes == 2 ? lon + (eye ? -0.5f : 0.5f) * disp : lon;
}

typedef struct Detector Detector;
Detector *detector_create(void);
void detector_free(Detector *d);
/* Copies src to dst (when different), makes the reduced views and detects the faces.
 * extra(arg, i, thread) for i in [0, nextra) runs alongside. sampled: when the views were ready. */
int  detector_run(Detector *d, const Geom *g, const FbImage *src, const FbImage *dst, int detail, const FbYunet *net,
                  FbThreads *th, FbTask extra, void *arg, int nextra, double *sampled);
int  detector_faces(const Detector *d, int eye, const EyeFace **out);
/* Brightness patch around a face, zero mean and unit norm. Returns 0 if it has no texture. */
#define PATCH_N 16
int   detector_patch(const Detector *d, int eye, float lon, float lat, float size, float *out);
/* Best normalized correlation of the patch near a position; updates the position. */
float detector_search(const Detector *d, int eye, const float *patch, float size, float *lon, float *lat,
                      float lon_lo, float lon_hi, float lat_range);

/* ---- sampling and drawing ---------------------------------------------- */
/* Affine map from cell (i, j) of an n x n patch to local (u, v). */
typedef struct PatchMap { float u0, v0, ui, uj, vi, vj; } PatchMap;
void sample_patch(const FbImage *img, const Geom *g, int eye, float lon, float lat,
                  const PatchMap *m, int n, float *rgb, float scale);

typedef struct BlurFace {
    float lon, lat, disp, a, b, roll, alpha;    /* a, b: fully blurred ellipse half axes */
    float sigma;                                /* blur radius, radians */
    int   cut[4], ncut;                         /* nearer kept faces that must stay visible */
} BlurFace;
typedef struct Renderer Renderer;
Renderer *renderer_create(void);
void renderer_free(Renderer *r);
/* faces[0..nblur) are blurred; later entries are only referenced by cut[]. */
int  renderer_blur(Renderer *r, const Geom *g, const FbImage *src, const FbImage *dst,
                   const BlurFace *faces, int nblur, float softness, FbThreads *th);

typedef struct FbColor { float r, g, b; } FbColor;
void draw_ring(const Geom *g, const FbImage *dst, float lon, float lat, float disp,
               float a, float b, float roll, FbColor c);
/* Text centred on lon, sitting above lat. size: letter height in radians. */
void draw_label(const Geom *g, const FbImage *dst, float lon, float lat, float disp,
                float size, const char *text, FbColor c);

/* ---- identity ---------------------------------------------------------- */
#define FB_MAX_PEOPLE 60
#define FB_MAX_SAMPLES 4
typedef struct Person { int number, n; int8_t s[FB_MAX_SAMPLES][FB_EMBED_DIM]; } Person;
typedef struct Gallery { int n, next; Person p[FB_MAX_PEOPLE]; } Gallery;
void  gallery_reset(Gallery *g);
void  gallery_parse(Gallery *g, const char *text);
char *gallery_format(const Gallery *g);         /* malloc'ed */
float person_similarity(const Person *p, const float *e);
void  person_add(Person *p, const float *e);
/* Aligned 112x112 RGB recognition crop. Returns quality 0..1 (0 = unusable). */
#define FB_CROP_BYTES (112 * 112 * 3)
float face_crop(const FbImage *src, const Geom *g, const Face *f, uint8_t *crop);
float face_quality(const Geom *g, const Face *f);
#define FB_CLEAR_FACE 0.4f          /* quality from which a face gets a number... */
#define FB_SAME_PERSON 0.38f
#define FB_SURE_FACE 0.75f          /* ...if it is this surely a face */

/* ---- letters for what cannot be recognized ------------------------------ */
#define FB_MAX_LABEL 5000           /* A..Z, AA..ZZ, AAA... */
#define FB_MAX_MARKS 6000
#define LOOK_N 8
typedef struct Mark { int id, t; float lon, lat, h; uint8_t look[LOOK_N * LOOK_N]; } Mark;
typedef struct Labels { int n, next; Mark m[FB_MAX_MARKS]; } Labels;
void  labels_reset(Labels *l);
void  labels_parse(Labels *l, const char *text);
char *labels_append(const Labels *l, char *s);
int   labels_find(const Geom *g, const Labels *l, const Mark *q, const uint8_t *taken, float *dist);
int   labels_recorded(const Geom *g, const Labels *l, const Mark *q);
int   labels_mark(const Geom *g, Labels *l, const Mark *q, int id, int must, int *changed);
void  labels_merge(Labels *l, int from, int to);
int   label_listed(const char *s, int id);
void  label_name(int id, char out[4]);
void  look_from_patch(const float *patch, uint8_t *look);
float look_similarity(const uint8_t *a, const uint8_t *b);
#endif
