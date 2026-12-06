#include "sys.h"
#include "image.h"
#include "i18n.h"
#include "util.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

static unsigned le16(const unsigned char *p)
{
    return (unsigned)p[0] | (unsigned)p[1] << 8;
}

static unsigned long le32(const unsigned char *p)
{
    return (unsigned long)p[0] | (unsigned long)p[1] << 8 | (unsigned long)p[2] << 16 |
           (unsigned long)p[3] << 24;
}

static int fail(char *err, size_t n, const char *what)
{
    snprintf(err, n, "%s", what);
    return -1;
}

static int damaged(char *err, size_t n)
{
    return fail(err, n, tr("the image is damaged"));
}

int img_alloc(Image *im, long w, long h, char *err, size_t errlen)
{
    if (w <= 0 || h <= 0 || w > 65535 || h > 65535)
        return damaged(err, errlen);
    if ((unsigned long)w * (unsigned long)h > IMG_PIXELS_MAX) {
        snprintf(err, errlen, tr("the image is too large (%ld x %ld pixels)"), w, h);
        return -1;
    }
    im->w = (int)w;
    im->h = (int)h;
    im->px = xmalloc((size_t)w * (size_t)h * 4);
    memset(im->px, 0, (size_t)w * (size_t)h * 4);
    return 0;
}

/* ---- detecting ------------------------------------------------------------------------------- */

static int bmp_header_ok(unsigned long hs)
{
    return hs == 12 || hs == 40 || hs == 52 || hs == 56 || hs == 64 || hs == 108 || hs == 124;
}

int image_detect(const unsigned char *p, size_t n)
{
    if (n >= 8 && memcmp(p, "\x89PNG\r\n\x1a\n", 8) == 0)
        return IMG_PNG;
    if (n >= 3 && p[0] == 0xFF && p[1] == 0xD8 && p[2] == 0xFF)
        return IMG_JPEG;
    if (n >= 6 && (memcmp(p, "GIF87a", 6) == 0 || memcmp(p, "GIF89a", 6) == 0))
        return IMG_GIF;
    if (n >= 18 && p[0] == 'B' && p[1] == 'M' && bmp_header_ok(le32(p + 14)))
        return IMG_BMP;
    if (n >= 16 && p[0] == 0 && p[1] == 0 && (p[2] == 1 || p[2] == 2) && p[3] == 0 &&
        le16(p + 4) > 0 && le16(p + 4) <= 256 && p[9] == 0 && le32(p + 14) > 0)
        return IMG_ICO;
    if (n >= 3 && p[0] == 'P' && (p[1] == '5' || p[1] == '6') &&
        (p[2] == ' ' || p[2] == '\n' || p[2] == '\r' || p[2] == '\t'))
        return IMG_PNM;
    return IMG_NONE;
}

int image_detect_file(const char *path)
{
    unsigned char b[32];
    size_t n;
    FILE *f = fopen(path, "rb");

    if (!f)
        return IMG_NONE;
    n = fread(b, 1, sizeof b, f);
    fclose(f);
    return image_detect(b, n);
}

const char *image_format_name(int fmt)
{
    static const char *const names[] = { "", "PNG", "JPEG", "GIF", "BMP", "ICO", "PNM" };

    return fmt > 0 && fmt <= IMG_PNM ? names[fmt] : "";
}

int image_name_like(const char *name)
{
    static const char *const ext[] = {
        "png", "jpg", "jpeg", "jpe", "jfif", "gif", "bmp", "dib", "ico", "cur", "ppm", "pgm", "pnm"
    };
    const char *dot = strrchr(name, '.');
    size_t i;

    if (!dot || strchr(dot, '/'))
        return 0;
    for (i = 0; i < sizeof ext / sizeof ext[0]; i++)
        if (strcasecmp(dot + 1, ext[i]) == 0)
            return 1;
    return 0;
}

/* ---- GIF ------------------------------------------------------------------------------------- */

/* The LZW codes of data, as n color indexes in out: 0, or -1 when the data are wrong. */
static int lzw(const unsigned char *data, size_t dn, int mcs, unsigned char *out, size_t n)
{
    static unsigned short prefix[4096];
    static unsigned char suffix[4096], stack[4097];
    int clear = 1 << mcs, eoi = clear + 1, next = clear + 2, size = mcs + 1, old = -1, code, c;
    unsigned long bits = 0;
    int nb = 0;
    size_t i = 0, k = 0, sp;
    unsigned char first = 0;

    if (mcs < 2 || mcs > 11)
        return -1;
    while (k < n) {
        while (nb < size) {
            if (i >= dn)
                return k > 0 ? 0 : -1;      /* cut short: the rest stays transparent */
            bits |= (unsigned long)data[i++] << nb;
            nb += 8;
        }
        code = (int)(bits & ((1UL << size) - 1));
        bits >>= size;
        nb -= size;
        if (code == clear) {
            size = mcs + 1;
            next = clear + 2;
            old = -1;
            continue;
        }
        if (code == eoi)
            break;
        if (old < 0) {
            if (code >= clear)
                return -1;
            out[k++] = (unsigned char)code;
            old = code;
            first = (unsigned char)code;
            continue;
        }
        sp = 0;
        c = code;
        if (code >= next) {
            if (code > next)
                return -1;
            stack[sp++] = first;            /* the code being made: the old string and its start */
            c = old;
        }
        while (c >= clear) {
            if (sp >= 4096 || c >= next)
                return -1;
            stack[sp++] = suffix[c];
            c = prefix[c];
        }
        first = (unsigned char)c;
        stack[sp++] = first;
        while (sp > 0 && k < n)
            out[k++] = stack[--sp];
        if (next < 4096) {
            prefix[next] = (unsigned short)old;
            suffix[next] = first;
            next++;
            if (next == 1 << size && size < 12)
                size++;
        }
        old = code;
    }
    return 0;
}

static int img_gif(Image *im, const unsigned char *p, size_t n, char *err, size_t errlen)
{
    size_t pos = 13, gn = 0;
    const unsigned char *gct = NULL;
    int trans = -1;

    if (n < 13)
        return damaged(err, errlen);
    if (p[10] & 0x80) {
        gct = p + 13;
        gn = (size_t)2 << (p[10] & 7);
        pos += 3 * gn;
    }
    while (pos < n) {
        unsigned char b = p[pos++];

        if (b == 0x21) {                    /* an extension: transparency of the first frame */
            unsigned char label;

            if (pos >= n)
                break;
            label = p[pos++];
            if (label == 0xF9 && pos + 5 < n && p[pos] >= 4 && (p[pos + 1] & 1))
                trans = p[pos + 4];
            while (pos < n && p[pos]) {
                pos += 1 + (size_t)p[pos];
            }
            pos++;
        } else if (b == 0x2C) {
            long x, y, w, h, sw, sh;
            const unsigned char *ct = gct;
            size_t cn = gn, total, i, dn = 0;
            unsigned char *data, *idx;
            int inter, mcs, r;

            if (pos + 10 > n)
                break;
            x = le16(p + pos);
            y = le16(p + pos + 2);
            w = le16(p + pos + 4);
            h = le16(p + pos + 6);
            inter = (p[pos + 8] & 0x40) != 0;
            if (p[pos + 8] & 0x80) {
                ct = p + pos + 9;
                cn = (size_t)2 << (p[pos + 8] & 7);
                pos += 3 * cn;
            }
            pos += 9;
            if (!ct || pos >= n || (size_t)(ct - p) + 3 * cn > n)
                return damaged(err, errlen);
            mcs = p[pos++];
            sw = le16(p + 6);
            sh = le16(p + 8);
            if (sw < x + w || sh < y + h) {
                sw = x + w > sw ? x + w : sw;
                sh = y + h > sh ? y + h : sh;
            }
            if (img_alloc(im, sw, sh, err, errlen) < 0)
                return -1;
            if (w <= 0 || h <= 0)
                return 0;
            /* the sub-blocks of the frame, one after the other */
            data = xmalloc(n - pos + 1);
            while (pos < n && p[pos]) {
                size_t len = p[pos];

                if (pos + 1 + len > n)
                    len = n - pos - 1;
                memcpy(data + dn, p + pos + 1, len);
                dn += len;
                pos += 1 + len;
            }
            total = (size_t)w * (size_t)h;
            idx = xmalloc(total);
            memset(idx, trans >= 0 ? trans : 0, total);
            r = lzw(data, dn, mcs, idx, total);
            free(data);
            if (r < 0) {
                free(idx);
                image_free(im);
                return damaged(err, errlen);
            }
            for (i = 0; i < total; i++) {
                long row = (long)(i / (size_t)w), col = (long)(i % (size_t)w), ry = row;
                unsigned char *o;

                if (inter) {
                    /* the rows of the four passes: every 8th from 0, from 4, every 4th from 2,
                     * every other one from 1 */
                    long p1 = (h + 7) / 8, p2 = (h + 3) / 8, p3 = (h + 1) / 4;

                    if (row < p1)
                        ry = row * 8;
                    else if (row < p1 + p2)
                        ry = (row - p1) * 8 + 4;
                    else if (row < p1 + p2 + p3)
                        ry = (row - p1 - p2) * 4 + 2;
                    else
                        ry = (row - p1 - p2 - p3) * 2 + 1;
                }
                if (idx[i] == trans || idx[i] >= cn)
                    continue;
                o = im->px + ((size_t)(y + ry) * (size_t)im->w + (size_t)(x + col)) * 4;
                o[0] = ct[idx[i] * 3];
                o[1] = ct[idx[i] * 3 + 1];
                o[2] = ct[idx[i] * 3 + 2];
                o[3] = 255;
            }
            free(idx);
            return 0;
        } else {
            break;                          /* the end (0x3B) or something not known */
        }
    }
    return damaged(err, errlen);
}

/* ---- BMP and ICO ----------------------------------------------------------------------------- */

/* A channel of a pixel with its mask, made 0-255. */
static unsigned channel(unsigned long v, unsigned long mask)
{
    int shift = 0;
    unsigned long max;

    if (!mask)
        return 255;
    while (!(mask & 1)) {
        mask >>= 1;
        shift++;
    }
    max = mask;
    return (unsigned)(((v >> shift) & mask) * 255 / max);
}

/* The bitmap of a DIB header d (dn bytes from it to the end of the data); bits: the pixels, or
 * NULL when they follow the palette (in an icon, with the AND mask after them). */
static int bmp_body(Image *im, const unsigned char *d, size_t dn, const unsigned char *bits,
                    int ico, char *err, size_t errlen)
{
    unsigned long hs, comp = 0, ncol = 0, masks[4] = { 0, 0, 0, 0 };
    long w, h, y, x;
    int bpp, top = 0, core, pe, any_alpha = 0;
    const unsigned char *pal, *end = d + dn;
    size_t stride, palsz;

    if (dn < 16)
        return damaged(err, errlen);
    hs = le32(d);
    core = hs == 12;
    if (core) {
        w = (long)le16(d + 4);
        h = (long)le16(d + 6);
        bpp = (int)le16(d + 10);
    } else {
        if (!bmp_header_ok(hs) || dn < 40)
            return damaged(err, errlen);
        w = (long)(int)le32(d + 4);
        h = (long)(int)le32(d + 8);
        bpp = (int)le16(d + 14);
        comp = le32(d + 16);
        ncol = le32(d + 32);
    }
    if (h < 0) {
        top = 1;
        h = -h;
    }
    if (ico)
        h /= 2;                             /* the colors, then the AND mask */
    if (comp != 0 && comp != 3 && comp != 6)
        return fail(err, errlen, tr("compressed BMP images are not supported"));
    if (bpp != 1 && bpp != 4 && bpp != 8 && bpp != 16 && bpp != 24 && bpp != 32)
        return damaged(err, errlen);
    pe = core ? 3 : 4;
    pal = d + hs;
    if (comp == 3 || comp == 6) {
        const unsigned char *m = hs >= 52 ? d + 40 : d + hs;
        int k, nm = comp == 6 || hs >= 56 ? 4 : 3;

        if (m + 4 * nm > end)
            return damaged(err, errlen);
        for (k = 0; k < nm; k++)
            masks[k] = le32(m + 4 * k);
        if (hs < 52)
            pal += 4 * nm;
    } else if (bpp == 16) {
        masks[0] = 0x7C00;
        masks[1] = 0x03E0;
        masks[2] = 0x001F;
    } else if (bpp == 32) {
        masks[0] = 0xFF0000;
        masks[1] = 0xFF00;
        masks[2] = 0xFF;
        masks[3] = 0xFF000000UL;            /* used only when some pixel has it */
    }
    palsz = bpp <= 8 ? (ncol ? ncol : 1UL << bpp) : 0;
    if (palsz > 256)
        palsz = 256;
    if (!bits)
        bits = pal + palsz * (size_t)pe;
    stride = ((size_t)w * (size_t)bpp + 31) / 32 * 4;
    if (img_alloc(im, w, h, err, errlen) < 0)
        return -1;
    if (bits < d || bits + stride * (size_t)h > end || pal + palsz * (size_t)pe > end) {
        image_free(im);
        return damaged(err, errlen);
    }
    for (y = 0; y < h; y++) {
        const unsigned char *row = bits + stride * (size_t)(top ? y : h - 1 - y);
        unsigned char *o = im->px + (size_t)y * (size_t)w * 4;

        for (x = 0; x < w; x++, o += 4) {
            unsigned long v;

            if (bpp <= 8) {
                unsigned ix = bpp == 8 ? row[x] : bpp == 4 ? (row[x / 2] >> (x & 1 ? 0 : 4)) & 15
                                                           : (row[x / 8] >> (7 - x % 8)) & 1;

                if (ix >= palsz)
                    ix = 0;
                o[0] = pal[ix * (size_t)pe + 2];
                o[1] = pal[ix * (size_t)pe + 1];
                o[2] = pal[ix * (size_t)pe];
                o[3] = 255;
                continue;
            }
            if (bpp == 24) {
                o[0] = row[x * 3 + 2];
                o[1] = row[x * 3 + 1];
                o[2] = row[x * 3];
                o[3] = 255;
                continue;
            }
            v = bpp == 16 ? le16(row + x * 2) : le32(row + x * 4);
            o[0] = (unsigned char)channel(v, masks[0]);
            o[1] = (unsigned char)channel(v, masks[1]);
            o[2] = (unsigned char)channel(v, masks[2]);
            o[3] = masks[3] ? (unsigned char)channel(v, masks[3]) : 255;
            any_alpha |= masks[3] && (v & masks[3]);
        }
    }
    /* a 32-bit image whose alpha is all 0 does not use it */
    if (bpp == 32 && masks[3] && !any_alpha) {
        size_t i;

        for (i = 0; i < (size_t)w * (size_t)h; i++)
            im->px[i * 4 + 3] = 255;
    }
    /* the AND mask of an icon: 1 is transparent (unless the colors have their alpha) */
    if (ico && !(bpp == 32 && any_alpha)) {
        const unsigned char *mask = bits + stride * (size_t)h;
        size_t ms = ((size_t)w + 31) / 32 * 4;

        if (mask + ms * (size_t)h <= end)
            for (y = 0; y < h; y++) {
                const unsigned char *row = mask + ms * (size_t)(top ? y : h - 1 - y);

                for (x = 0; x < w; x++)
                    if ((row[x / 8] >> (7 - x % 8)) & 1)
                        im->px[((size_t)y * (size_t)w + (size_t)x) * 4 + 3] = 0;
            }
    }
    return 0;
}

static int img_bmp(Image *im, const unsigned char *p, size_t n, char *err, size_t errlen)
{
    unsigned long off;

    if (n < 26)
        return damaged(err, errlen);
    off = le32(p + 10);
    if (off >= n)
        return damaged(err, errlen);
    return bmp_body(im, p + 14, n - 14, p + off, 0, err, errlen);
}

static int img_ico(Image *im, const unsigned char *p, size_t n, char *err, size_t errlen)
{
    unsigned count = le16(p + 4), i, best = 0;
    long best_score = -1;
    unsigned long off, size;

    if (6 + 16 * (size_t)count > n)
        return damaged(err, errlen);
    /* the largest image, then the one with the most colors */
    for (i = 0; i < count; i++) {
        const unsigned char *e = p + 6 + 16 * i;
        long w = e[0] ? e[0] : 256, h = e[1] ? e[1] : 256, score = w * h * 64 + le16(e + 6);

        if (score > best_score) {
            best_score = score;
            best = i;
        }
    }
    size = le32(p + 6 + 16 * best + 8);
    off = le32(p + 6 + 16 * best + 12);
    if (off >= n || size > n - off)
        return damaged(err, errlen);
    if (size >= 8 && memcmp(p + off, "\x89PNG\r\n\x1a\n", 8) == 0)
        return img_png(im, p + off, size, err, errlen);
    return bmp_body(im, p + off, size, NULL, 1, err, errlen);
}

/* ---- PNM ------------------------------------------------------------------------------------- */

/* The next number of the header, past blanks and comments; -1 when there is none. */
static long pnm_num(const unsigned char *p, size_t n, size_t *pos)
{
    long v = 0;
    int any = 0;

    while (*pos < n) {
        if (p[*pos] == '#') {
            while (*pos < n && p[*pos] != '\n')
                (*pos)++;
        } else if (p[*pos] == ' ' || p[*pos] == '\t' || p[*pos] == '\r' || p[*pos] == '\n') {
            (*pos)++;
        } else {
            break;
        }
    }
    while (*pos < n && p[*pos] >= '0' && p[*pos] <= '9' && v < 1000000) {
        v = v * 10 + (p[*pos] - '0');
        (*pos)++;
        any = 1;
    }
    return any ? v : -1;
}

static int img_pnm(Image *im, const unsigned char *p, size_t n, char *err, size_t errlen)
{
    size_t pos = 2, i, ch = p[1] == '6' ? 3 : 1, bps;
    long w = pnm_num(p, n, &pos), h = pnm_num(p, n, &pos), max = pnm_num(p, n, &pos);

    if (w <= 0 || h <= 0 || max <= 0 || max > 65535 || pos >= n)
        return damaged(err, errlen);
    pos++;                                  /* the one blank after the header */
    bps = max > 255 ? 2 : 1;
    if (img_alloc(im, w, h, err, errlen) < 0)
        return -1;
    if (pos + (size_t)w * (size_t)h * ch * bps > n) {
        image_free(im);
        return damaged(err, errlen);
    }
    for (i = 0; i < (size_t)w * (size_t)h; i++) {
        size_t c;
        unsigned v[3];

        for (c = 0; c < ch; c++) {
            const unsigned char *s = p + pos + (i * ch + c) * bps;
            unsigned long raw = bps == 2 ? (unsigned long)s[0] << 8 | s[1] : s[0];

            v[c] = (unsigned)(raw * 255 / (unsigned long)max);
        }
        im->px[i * 4] = (unsigned char)v[0];
        im->px[i * 4 + 1] = (unsigned char)(ch == 3 ? v[1] : v[0]);
        im->px[i * 4 + 2] = (unsigned char)(ch == 3 ? v[2] : v[0]);
        im->px[i * 4 + 3] = 255;
    }
    return 0;
}

/* ---- all of them ----------------------------------------------------------------------------- */

int image_decode(Image *im, const unsigned char *p, size_t n, char *err, size_t errlen)
{
    int fmt = image_detect(p, n), r;
    size_t i;

    memset(im, 0, sizeof *im);
    switch (fmt) {
    case IMG_PNG: r = img_png(im, p, n, err, errlen); break;
    case IMG_JPEG: r = img_jpeg(im, p, n, err, errlen); break;
    case IMG_GIF: r = img_gif(im, p, n, err, errlen); break;
    case IMG_BMP: r = img_bmp(im, p, n, err, errlen); break;
    case IMG_ICO: r = img_ico(im, p, n, err, errlen); break;
    case IMG_PNM: r = img_pnm(im, p, n, err, errlen); break;
    default: return fail(err, errlen, tr("not an image xted can show"));
    }
    if (r < 0) {
        image_free(im);
        return -1;
    }
    im->fmt = fmt;
    for (i = 0; i < (size_t)im->w * (size_t)im->h && !im->alpha; i++)
        im->alpha = im->px[i * 4 + 3] != 255;
    return 0;
}

int image_load(Image *im, const char *path, char *err, size_t errlen)
{
    FILE *f = fopen(path, "rb");
    unsigned char *p;
    size_t cap = 65536, n = 0, got;
    int r;

    memset(im, 0, sizeof *im);
    if (!f) {
        snprintf(err, errlen, "%s", strerror(errno));
        return -1;
    }
    p = xmalloc(cap);
    while ((got = fread(p + n, 1, cap - n, f)) > 0) {
        n += got;
        if (n > IMG_FILE_MAX) {
            fclose(f);
            free(p);
            return fail(err, errlen, tr("the file is too large to be shown"));
        }
        if (n == cap) {
            cap *= 2;
            p = xrealloc(p, cap);
        }
    }
    fclose(f);
    r = image_decode(im, p, n, err, errlen);
    free(p);
    return r;
}

void imgdoc_free(ImgDoc *g)
{
    image_free(&g->im);
    free(g->sc);
    free(g->raw);
    g->sc = g->raw = NULL;
}

void image_free(Image *im)
{
    free(im->px);
    im->px = NULL;
    im->w = im->h = 0;
}

unsigned char *image_shrink(const Image *im, int num, int den, int *ow, int *oh)
{
    long w = ((long)im->w * num + den / 2) / den, h = ((long)im->h * num + den / 2) / den;
    long x, y, sx, sy;
    unsigned char *out;
    size_t *xs;

    w = w < 1 ? 1 : w;
    h = h < 1 ? 1 : h;
    out = xmalloc((size_t)w * (size_t)h * 4);
    xs = xmalloc(((size_t)w + 1) * sizeof *xs);
    for (x = 0; x <= w; x++)
        xs[x] = (size_t)((long long)x * im->w / w);
    for (y = 0; y < h; y++) {
        long y0 = (long)((long long)y * im->h / h), y1 = (long)((long long)(y + 1) * im->h / h);

        if (y1 <= y0)
            y1 = y0 + 1;
        for (x = 0; x < w; x++) {
            unsigned long r = 0, g = 0, b = 0, a = 0, cnt = 0;
            long x0 = (long)xs[x], x1 = (long)xs[x + 1];
            unsigned char *o = out + ((size_t)y * (size_t)w + (size_t)x) * 4;

            if (x1 <= x0)
                x1 = x0 + 1;
            for (sy = y0; sy < y1; sy++) {
                const unsigned char *s = im->px + ((size_t)sy * (size_t)im->w + (size_t)x0) * 4;

                for (sx = x0; sx < x1; sx++, s += 4) {
                    r += (unsigned long)s[0] * s[3];
                    g += (unsigned long)s[1] * s[3];
                    b += (unsigned long)s[2] * s[3];
                    a += s[3];
                    cnt++;
                }
            }
            o[0] = (unsigned char)(a ? r / a : 0);
            o[1] = (unsigned char)(a ? g / a : 0);
            o[2] = (unsigned char)(a ? b / a : 0);
            o[3] = (unsigned char)(a / cnt);
        }
    }
    free(xs);
    *ow = (int)w;
    *oh = (int)h;
    return out;
}
