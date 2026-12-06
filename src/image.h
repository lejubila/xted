#ifndef XTED_IMAGE_H
#define XTED_IMAGE_H

#include <stddef.h>

/* Images read with no library: PNG, JPEG (baseline and progressive), GIF (the first frame), BMP,
 * ICO and PNM, decoded to RGBA. Nothing here knows the terminal. */

enum { IMG_NONE = 0, IMG_PNG, IMG_JPEG, IMG_GIF, IMG_BMP, IMG_ICO, IMG_PNM };

#define IMG_FILE_MAX ((size_t)64 << 20)     /* larger files are not shown */
#define IMG_PIXELS_MAX 50000000UL           /* 4 bytes each in memory */

typedef struct {
    int w, h;
    unsigned char *px;      /* w * h * 4 bytes: R, G, B, A, rows from the top */
    int fmt;                /* IMG_* */
    int alpha;              /* some pixel is not opaque */
} Image;

/* An image shown by the editor (Doc.img): the pixels, and the same shrunk for the zoom in use
 * (num/den, made by editor_img_prepare). */
typedef struct ImgDoc {
    Image im;
    long long fsize;        /* the bytes of the file */
    int checker;            /* the transparent pixels on a checkerboard */
    unsigned char *sc;      /* the image at num/den (< 1), sw x sh */
    int sw, sh, snum, sden;
    unsigned char *raw;     /* the bytes, when they came from stdin (xted --cat into a pipe) */
    size_t rawn;
} ImgDoc;

void imgdoc_free(ImgDoc *g);

/* The format of a file from its first bytes (16 are enough): IMG_*, IMG_NONE when unknown. */
int image_detect(const unsigned char *p, size_t n);
/* The format of path, from its first bytes; IMG_NONE when it is none or cannot be read. */
int image_detect_file(const char *path);
/* The name of a format: "PNG", "JPEG"… */
const char *image_format_name(int fmt);
/* A name that images usually have (.png, .jpg…), for the other images of a folder. */
int image_name_like(const char *name);
/* Decodes the n bytes at p: 0, or -1 with err. */
int image_decode(Image *im, const unsigned char *p, size_t n, char *err, size_t errlen);
/* Reads and decodes path (at most IMG_FILE_MAX bytes): 0, or -1 with err. */
int image_load(Image *im, const char *path, char *err, size_t errlen);
void image_free(Image *im);

/* im scaled by num/den (num < den), averaging the pixels each new one covers (with their
 * alpha): a new image of *w x *h, never smaller than 1 x 1. */
unsigned char *image_shrink(const Image *im, int num, int den, int *w, int *h);

/* The decoders (png.c, jpeg.c, image.c): im->w, h, px filled; -1 with err. */
int img_png(Image *im, const unsigned char *p, size_t n, char *err, size_t errlen);
int img_jpeg(Image *im, const unsigned char *p, size_t n, char *err, size_t errlen);
/* The pixels allocated for w x h, after checking the size (IMG_PIXELS_MAX). */
int img_alloc(Image *im, long w, long h, char *err, size_t errlen);

#endif
