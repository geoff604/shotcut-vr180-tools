/* nn.h - minimal CNN inference for YuNet (detector) and SFace (recognizer) (MIT License) */
#ifndef FB_NN_H
#define FB_NN_H
#include <stddef.h>
#include <stdint.h>

typedef struct FbYunet FbYunet;
typedef struct FbSface FbSface;

typedef struct FbDet {
    float x, y, w, h;   /* box: top-left and size, in input pixels */
    float kp[5][2];     /* right eye, left eye, nose, right and left mouth corner */
    float score;
} FbDet;

#define FB_EMBED_DIM 128

FbYunet *fb_yunet_create(void);
void     fb_yunet_free(FbYunet *n);
/* Scratch bytes needed for a w x h input (both multiples of 32). */
size_t   fb_yunet_scratch(int w, int h);
/* img: 8-bit R,G,B rows. Returns up to max detections above min_score, before NMS. */
int      fb_yunet_run(const FbYunet *n, const uint8_t *img, ptrdiff_t stride, int w, int h,
                      float min_score, FbDet *out, int max, void *scratch);

FbSface *fb_sface_create(void);
void     fb_sface_free(FbSface *n);
size_t   fb_sface_scratch(void);
/* rgb: 112x112x3 aligned face, 8-bit. Writes a unit-length embedding. */
void     fb_sface_run(const FbSface *n, const uint8_t *rgb, float out[FB_EMBED_DIM], void *scratch);

void *fb_aligned_alloc(size_t bytes);
void  fb_aligned_free(void *p);
#endif
