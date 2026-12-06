#include "image.h"
#include "i18n.h"
#include "util.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* JPEG, baseline and progressive (Huffman, 8-bit samples): the coefficients of every block are
 * kept until the end of the file, then turned into pixels. */

static const unsigned char zz[64] = {
    0, 1, 8, 16, 9, 2, 3, 10, 17, 24, 32, 25, 18, 11, 4, 5, 12, 19, 26, 33, 40, 48, 41, 34, 27,
    20, 13, 6, 7, 14, 21, 28, 35, 42, 49, 56, 57, 50, 43, 36, 29, 22, 15, 23, 30, 37, 44, 51, 58,
    59, 52, 45, 38, 31, 39, 46, 53, 60, 61, 54, 47, 55, 62, 63
};

/* T[x][u]: C(u) cos((2x + 1) u pi / 16) / 2, the inverse DCT one dimension at a time. */
static const float idct_t[8][8] = {
    { 0.353553391f, 0.490392640f, 0.461939766f, 0.415734806f, 0.353553391f, 0.277785117f,
      0.191341716f, 0.097545161f },
    { 0.353553391f, 0.415734806f, 0.191341716f, -0.097545161f, -0.353553391f, -0.490392640f,
      -0.461939766f, -0.277785117f },
    { 0.353553391f, 0.277785117f, -0.191341716f, -0.490392640f, -0.353553391f, 0.097545161f,
      0.461939766f, 0.415734806f },
    { 0.353553391f, 0.097545161f, -0.461939766f, -0.277785117f, 0.353553391f, 0.415734806f,
      -0.191341716f, -0.490392640f },
    { 0.353553391f, -0.097545161f, -0.461939766f, 0.277785117f, 0.353553391f, -0.415734806f,
      -0.191341716f, 0.490392640f },
    { 0.353553391f, -0.277785117f, -0.191341716f, 0.490392640f, -0.353553391f, -0.097545161f,
      0.461939766f, -0.415734806f },
    { 0.353553391f, -0.415734806f, 0.191341716f, 0.097545161f, -0.353553391f, 0.490392640f,
      -0.461939766f, 0.277785117f },
    { 0.353553391f, -0.490392640f, 0.461939766f, -0.415734806f, 0.353553391f, -0.277785117f,
      0.191341716f, -0.097545161f },
};

typedef struct {
    long maxcode[18];
    int valptr[17], mincode[17];
    unsigned char vals[256];
    unsigned short fast[512];   /* the codes of at most 9 bits: length << 8 | value */
    int ok;
} JHuff;

typedef struct {
    int id, h, v, tq, td, ta;
    int bw, bh;                 /* blocks in a row and in a column, whole MCUs */
    short *coef;                /* bw * bh blocks of 64, in natural order */
    int pred;
} JComp;

typedef struct {
    const unsigned char *p;
    size_t n, pos;
    unsigned long buf;          /* the next bits from bit 31 down */
    int cnt, marker;
    unsigned short q[4][64];
    JHuff dc[4], ac[4];
    JComp c[4];
    int nc, w, h, hmax, vmax, mcux, mcuy, progressive, restart, eobrun, transform, orient;
} Jpg;

static void jfill(Jpg *j)
{
    while (j->cnt <= 24) {
        unsigned b = 0;

        if (!j->marker && j->pos < j->n) {
            b = j->p[j->pos];
            if (b == 0xFF) {
                unsigned c = j->pos + 1 < j->n ? j->p[j->pos + 1] : 0xD9;

                if (c == 0x00) {
                    j->pos += 2;
                } else {
                    j->marker = 1;          /* the end of the data: zeros from here */
                    b = 0;
                }
            } else {
                j->pos++;
            }
        }
        j->buf |= (unsigned long)b << (24 - j->cnt);
        j->cnt += 8;
    }
}

static unsigned jbits(Jpg *j, int n)
{
    unsigned v;

    if (n == 0)
        return 0;
    jfill(j);
    v = (unsigned)((j->buf & 0xFFFFFFFFUL) >> (32 - n));
    j->buf = (j->buf << n) & 0xFFFFFFFFUL;
    j->cnt -= n;
    return v;
}

static int extend(unsigned v, int s)
{
    return s == 0 ? 0 : v < (1u << (s - 1)) ? (int)v - (1 << s) + 1 : (int)v;
}

static int jdecode(Jpg *j, const JHuff *h)
{
    unsigned e;
    int l;

    if (!h->ok)
        return -1;
    jfill(j);
    e = h->fast[(j->buf & 0xFFFFFFFFUL) >> 23];
    if (e) {
        l = (int)(e >> 8);
        j->buf = (j->buf << l) & 0xFFFFFFFFUL;
        j->cnt -= l;
        return (int)(e & 255);
    }
    for (l = 10; l <= 16; l++) {
        long code = (long)((j->buf & 0xFFFFFFFFUL) >> (32 - l));

        if (code <= h->maxcode[l]) {
            int k = h->valptr[l] + (int)(code - h->mincode[l]);

            j->buf = (j->buf << l) & 0xFFFFFFFFUL;
            j->cnt -= l;
            return k < 256 ? h->vals[k] : -1;
        }
    }
    return -1;
}

/* A DHT segment (one or more tables). */
static int read_dht(Jpg *j, const unsigned char *s, size_t len)
{
    size_t pos = 0;

    while (pos + 17 <= len) {
        int tc = s[pos] >> 4, th = s[pos] & 15, l, k = 0, total = 0;
        long code = 0;
        JHuff *h;

        if (tc > 1 || th > 3)
            return -1;
        h = tc ? &j->ac[th] : &j->dc[th];
        for (l = 1; l <= 16; l++)
            total += s[pos + (size_t)l];
        if (total > 256 || pos + 17 + (size_t)total > len)
            return -1;
        memcpy(h->vals, s + pos + 17, (size_t)total);
        memset(h->fast, 0, sizeof h->fast);
        for (l = 1; l <= 16; l++) {
            int cnt = s[pos + (size_t)l], i;

            h->valptr[l] = k;
            h->mincode[l] = (int)code;
            for (i = 0; i < cnt && l <= 9; i++) {
                long c = code + i, f, span = 1L << (9 - l);

                for (f = 0; f < span; f++)
                    h->fast[(c << (9 - l)) + f] = (unsigned short)(l << 8 | h->vals[k + i]);
            }
            code += cnt;
            k += cnt;
            h->maxcode[l] = cnt ? code - 1 : -1;
            code <<= 1;
        }
        h->maxcode[17] = 0x7FFFFFFFL;
        h->ok = 1;
        pos += 17 + (size_t)total;
    }
    return 0;
}

static int read_dqt(Jpg *j, const unsigned char *s, size_t len)
{
    size_t pos = 0;

    while (pos < len) {
        int pq = s[pos] >> 4, tq = s[pos] & 15, k;

        if (tq > 3 || pos + 1 + (pq ? 128 : 64) > len)
            return -1;
        for (k = 0; k < 64; k++)
            j->q[tq][zz[k]] = pq ? (unsigned short)(s[pos + 1 + 2 * k] << 8 | s[pos + 2 + 2 * k])
                                 : s[pos + 1 + k];
        pos += 1 + (pq ? 128 : 64);
    }
    return 0;
}

static int read_sof(Jpg *j, const unsigned char *s, size_t len, char *err, size_t errlen)
{
    int i;

    if (len < 6 || s[0] != 8 || j->nc) {
        snprintf(err, errlen, "%s", s[0] != 8 ? tr("JPEG images of 12 bits are not supported")
                                              : tr("the image is damaged"));
        return -1;
    }
    j->h = s[1] << 8 | s[2];
    j->w = s[3] << 8 | s[4];
    j->nc = s[5];
    if ((j->nc != 1 && j->nc != 3 && j->nc != 4) || len < 6 + 3 * (size_t)j->nc || j->h == 0) {
        snprintf(err, errlen, "%s", tr("the image is damaged"));
        return -1;
    }
    /* the size first, before the coefficients take memory */
    if (j->w == 0) {
        snprintf(err, errlen, "%s", tr("the image is damaged"));
        return -1;
    }
    if ((unsigned long)j->w * (unsigned long)j->h > IMG_PIXELS_MAX) {
        snprintf(err, errlen, tr("the image is too large (%ld x %ld pixels)"), (long)j->w,
                 (long)j->h);
        return -1;
    }
    j->hmax = j->vmax = 1;
    for (i = 0; i < j->nc; i++) {
        JComp *c = &j->c[i];

        c->id = s[6 + 3 * i];
        c->h = s[7 + 3 * i] >> 4;
        c->v = s[7 + 3 * i] & 15;
        c->tq = s[8 + 3 * i] & 3;
        if (c->h < 1 || c->h > 4 || c->v < 1 || c->v > 4) {
            snprintf(err, errlen, "%s", tr("the image is damaged"));
            return -1;
        }
        j->hmax = c->h > j->hmax ? c->h : j->hmax;
        j->vmax = c->v > j->vmax ? c->v : j->vmax;
    }
    j->mcux = (j->w + 8 * j->hmax - 1) / (8 * j->hmax);
    j->mcuy = (j->h + 8 * j->vmax - 1) / (8 * j->vmax);
    for (i = 0; i < j->nc; i++) {
        JComp *c = &j->c[i];
        size_t nb;

        c->bw = j->mcux * c->h;
        c->bh = j->mcuy * c->v;
        nb = (size_t)c->bw * (size_t)c->bh * 64;
        c->coef = xmalloc(nb * sizeof *c->coef);
        memset(c->coef, 0, nb * sizeof *c->coef);
    }
    return 0;
}

/* One block of a scan, by its kind (baseline, or one of the four progressive ones). */
static int block(Jpg *j, JComp *c, short *b, int ss, int se, int ah, int al)
{
    int k, r, s, rs, t;

    if (!j->progressive) {
        t = jdecode(j, &j->dc[c->td]);
        if (t < 0 || t > 16)
            return -1;
        c->pred += extend(jbits(j, t), t);
        b[0] = (short)c->pred;
        for (k = 1; k < 64; k++) {
            rs = jdecode(j, &j->ac[c->ta]);
            if (rs < 0)
                return -1;
            r = rs >> 4;
            s = rs & 15;
            if (s == 0) {
                if (r != 15)
                    break;
                k += 15;
                continue;
            }
            k += r;
            if (k > 63)
                return -1;
            b[zz[k]] = (short)extend(jbits(j, s), s);
        }
        return 0;
    }
    if (ss == 0) {
        if (ah == 0) {
            t = jdecode(j, &j->dc[c->td]);
            if (t < 0 || t > 16)
                return -1;
            c->pred += extend(jbits(j, t), t);
            b[0] = (short)(c->pred * (1 << al));
        } else if (jbits(j, 1)) {
            b[0] = (short)(b[0] | (1 << al));
        }
        return 0;
    }
    if (ah == 0) {
        if (j->eobrun > 0) {
            j->eobrun--;
            return 0;
        }
        for (k = ss; k <= se; k++) {
            rs = jdecode(j, &j->ac[c->ta]);
            if (rs < 0)
                return -1;
            r = rs >> 4;
            s = rs & 15;
            if (s == 0) {
                if (r < 15) {
                    j->eobrun = (1 << r) - 1 + (int)jbits(j, r);
                    break;
                }
                k += 15;
                continue;
            }
            k += r;
            if (k > 63)
                return -1;
            b[zz[k]] = (short)(extend(jbits(j, s), s) * (1 << al));
        }
        return 0;
    }
    /* refining the AC coefficients: a bit for each one already not zero, new ones of +-1 */
    {
        int p1 = 1 << al, m1 = -(1 << al);

        k = ss;
        if (j->eobrun <= 0) {
            while (k <= se) {
                int v = 0;

                rs = jdecode(j, &j->ac[c->ta]);
                if (rs < 0)
                    return -1;
                r = rs >> 4;
                s = rs & 15;
                if (s) {
                    v = jbits(j, 1) ? p1 : m1;
                } else if (r != 15) {
                    j->eobrun = (1 << r) + (int)jbits(j, r);
                    break;
                }
                while (k <= se) {
                    short *co = &b[zz[k]];

                    if (*co) {
                        if (jbits(j, 1) && (*co & p1) == 0)
                            *co = (short)(*co + (*co >= 0 ? p1 : m1));
                    } else {
                        if (r == 0) {
                            if (v)
                                *co = (short)v;
                            k++;
                            break;
                        }
                        r--;
                    }
                    k++;
                }
            }
        }
        if (j->eobrun > 0) {
            for (; k <= se; k++) {
                short *co = &b[zz[k]];

                if (*co && jbits(j, 1) && (*co & p1) == 0)
                    *co = (short)(*co + (*co >= 0 ? p1 : m1));
            }
            j->eobrun--;
        }
    }
    return 0;
}

/* After restart units: the RST marker, the bits and the predictions start again. */
static void restart(Jpg *j)
{
    int i;

    j->buf = 0;
    j->cnt = 0;
    j->marker = 0;
    while (j->pos + 1 < j->n && !(j->p[j->pos] == 0xFF && j->p[j->pos + 1] >= 0xD0 &&
                                  j->p[j->pos + 1] <= 0xD7))
        j->pos++;
    if (j->pos + 1 < j->n)
        j->pos += 2;
    for (i = 0; i < j->nc; i++)
        j->c[i].pred = 0;
    j->eobrun = 0;
}

/* A scan: its header s, then its data from j->pos. */
static int scan(Jpg *j, const unsigned char *s, size_t len)
{
    JComp *sc[4];
    int ns, i, ss, se, ah, al, units = 0;

    if (len < 1 || !j->nc)
        return -1;
    ns = s[0];
    if (ns < 1 || ns > 4 || len < 4 + 2 * (size_t)ns)
        return -1;
    for (i = 0; i < ns; i++) {
        int k;

        sc[i] = NULL;
        for (k = 0; k < j->nc; k++)
            if (j->c[k].id == s[1 + 2 * i])
                sc[i] = &j->c[k];
        if (!sc[i])
            return -1;
        sc[i]->td = s[2 + 2 * i] >> 4 & 3;
        sc[i]->ta = s[2 + 2 * i] & 3;
    }
    ss = s[1 + 2 * ns];
    se = s[2 + 2 * ns];
    ah = s[3 + 2 * ns] >> 4;
    al = s[3 + 2 * ns] & 15;
    if (ss > 63 || se > 63 || ss > se || al > 13)
        return -1;
    j->buf = 0;
    j->cnt = 0;
    j->marker = 0;
    j->eobrun = 0;
    for (i = 0; i < j->nc; i++)
        j->c[i].pred = 0;
    if (ns == 1) {
        /* not interleaved: the blocks of the component itself, without the MCU padding */
        JComp *c = sc[0];
        int cw = (j->w * c->h + j->hmax - 1) / j->hmax, ch = (j->h * c->v + j->vmax - 1) / j->vmax;
        int bx, by, nbx = (cw + 7) / 8, nby = (ch + 7) / 8;

        for (by = 0; by < nby; by++)
            for (bx = 0; bx < nbx; bx++) {
                if (j->restart && units > 0 && units % j->restart == 0)
                    restart(j);
                units++;
                if (block(j, c, c->coef + ((size_t)by * (size_t)c->bw + (size_t)bx) * 64, ss, se,
                          ah, al) < 0)
                    return -1;
            }
        return 0;
    }
    {
        int mx, my;

        for (my = 0; my < j->mcuy; my++)
            for (mx = 0; mx < j->mcux; mx++) {
                if (j->restart && units > 0 && units % j->restart == 0)
                    restart(j);
                units++;
                for (i = 0; i < ns; i++) {
                    JComp *c = sc[i];
                    int v, h;

                    for (v = 0; v < c->v; v++)
                        for (h = 0; h < c->h; h++) {
                            size_t bi = (size_t)(my * c->v + v) * (size_t)c->bw +
                                        (size_t)(mx * c->h + h);

                            if (block(j, c, c->coef + bi * 64, ss, se, ah, al) < 0)
                                return -1;
                        }
                }
            }
    }
    return 0;
}

/* The 8 x 8 samples of a block (dequantized here) into out, stride bytes a row. */
static void idct(const short *b, const unsigned short *q, unsigned char *out, size_t stride)
{
    float f[64], t[64];
    int x, y, u, v, umax = -1;

    for (v = 0; v < 64; v++)
        f[v] = (float)b[v] * (float)q[v];
    /* the columns: tmp[y][u] = sum over v of T[y][v] F[v][u]; empty columns skipped */
    for (u = 0; u < 8; u++) {
        int vmax = -1;

        for (v = 0; v < 8; v++)
            if (f[v * 8 + u] != 0.0f)
                vmax = v;
        if (vmax < 0) {
            for (y = 0; y < 8; y++)
                t[y * 8 + u] = 0.0f;
            continue;
        }
        umax = u;
        for (y = 0; y < 8; y++) {
            float s = 0.0f;

            for (v = 0; v <= vmax; v++)
                s += idct_t[y][v] * f[v * 8 + u];
            t[y * 8 + u] = s;
        }
    }
    for (y = 0; y < 8; y++)
        for (x = 0; x < 8; x++) {
            float s = 128.0f;
            int iv;

            for (u = 0; u <= umax; u++)
                s += idct_t[x][u] * t[y * 8 + u];
            iv = (int)(s + (s >= 0 ? 0.5f : -0.5f));
            out[(size_t)y * stride + (size_t)x] = (unsigned char)(iv < 0 ? 0 : iv > 255 ? 255 : iv);
        }
}

static unsigned char clamp(float v)
{
    return (unsigned char)(v < 0.0f ? 0 : v > 255.0f ? 255 : (int)(v + 0.5f));
}

/* The orientation of APP1 (Exif), 1 when there is none. */
static int exif_orient(const unsigned char *s, size_t len)
{
    const unsigned char *t = s + 6;
    size_t tl, off, k, cnt;
    int be;

    if (len < 14 || memcmp(s, "Exif\0\0", 6) != 0)
        return 1;
    tl = len - 6;
    be = t[0] == 'M';
#define R16(o) (be ? (unsigned)t[o] << 8 | t[(o) + 1] : (unsigned)t[(o) + 1] << 8 | t[o])
#define R32(o) (be ? (size_t)R16(o) << 16 | R16((o) + 2) : (size_t)R16((o) + 2) << 16 | R16(o))
    off = R32(4);
    if (off + 2 > tl)
        return 1;
    cnt = R16(off);
    for (k = 0; k < cnt && off + 2 + 12 * k + 12 <= tl; k++) {
        size_t e = off + 2 + 12 * k;

        if (R16(e) == 0x0112) {
            unsigned o = R16(e + 8);

            return o >= 1 && o <= 8 ? (int)o : 1;
        }
    }
#undef R16
#undef R32
    return 1;
}

/* The pixels turned as the camera says. */
static void orient(Image *im, int o)
{
    int W = o >= 5 ? im->h : im->w, H = o >= 5 ? im->w : im->h, x, y;
    unsigned char *px;

    if (o <= 1)
        return;
    px = xmalloc((size_t)W * (size_t)H * 4);
    for (y = 0; y < H; y++)
        for (x = 0; x < W; x++) {
            int sx, sy;

            switch (o) {
            case 2: sx = W - 1 - x; sy = y; break;
            case 3: sx = W - 1 - x; sy = H - 1 - y; break;
            case 4: sx = x; sy = H - 1 - y; break;
            case 5: sx = y; sy = x; break;
            case 6: sx = y; sy = im->h - 1 - x; break;
            case 7: sx = im->w - 1 - y; sy = im->h - 1 - x; break;
            default: sx = im->w - 1 - y; sy = x; break;
            }
            memcpy(px + ((size_t)y * (size_t)W + (size_t)x) * 4,
                   im->px + ((size_t)sy * (size_t)im->w + (size_t)sx) * 4, 4);
        }
    free(im->px);
    im->px = px;
    im->w = W;
    im->h = H;
}

/* For each of n output samples, the two input ones around it and the weight of the second
 * (0-256), for a component with f samples where the image has fmax. */
typedef struct {
    int *x0, *x1, *wx, *y0, *y1, *wy;
} Stretch;

static void stretch(int n, int f, int fmax, int *i0, int *i1, int *w)
{
    int k, last = (int)(((long)n * f + fmax - 1) / fmax) - 1;

    for (k = 0; k < n; k++) {
        /* the center of output sample k in input samples: (k + 1/2) f / fmax - 1/2, in 256ths */
        long pos = ((2L * k + 1) * f * 256 / fmax - 256) / 2;
        int a;

        if (f == fmax) {
            i0[k] = i1[k] = k;
            w[k] = 0;
            continue;
        }
        if (pos < 0)
            pos = 0;
        a = (int)(pos / 256);
        i0[k] = a > last ? last : a;
        i1[k] = a + 1 > last ? last : a + 1;
        w[k] = (int)(pos % 256);
    }
}

static void jfree(Jpg *j)
{
    int i;

    for (i = 0; i < 4; i++)
        free(j->c[i].coef);
}

int img_jpeg(Image *im, const unsigned char *p, size_t n, char *err, size_t errlen)
{
    Jpg *j = xmalloc(sizeof *j);
    unsigned char *plane[4] = { NULL, NULL, NULL, NULL };
    Stretch up[4];
    size_t pos = 2;
    int i, scans = 0, x, y, done = 0;

    memset(j, 0, sizeof *j);
    memset(up, 0, sizeof up);
    j->p = p;
    j->n = n;
    j->transform = -1;
    j->orient = 1;
    while (!done && pos + 4 <= n) {
        unsigned m;
        size_t len;
        const unsigned char *s;

        /* the next marker, past the data of a scan or fill bytes */
        while (pos + 1 < n && !(p[pos] == 0xFF && p[pos + 1] != 0 && p[pos + 1] != 0xFF &&
                                !(p[pos + 1] >= 0xD0 && p[pos + 1] <= 0xD7)))
            pos++;
        if (pos + 1 >= n)
            break;
        m = p[pos + 1];
        pos += 2;
        if (m == 0xD9)
            break;
        if (pos + 2 > n)
            break;
        len = (size_t)p[pos] << 8 | p[pos + 1];
        if (len < 2 || pos + len > n)
            break;
        s = p + pos + 2;
        len -= 2;
        pos += len + 2;
        switch (m) {
        case 0xC0: case 0xC1: case 0xC2:
            j->progressive = m == 0xC2;
            if (read_sof(j, s, len, err, errlen) < 0) {
                jfree(j);
                free(j);
                return -1;
            }
            break;
        case 0xC3: case 0xC5: case 0xC6: case 0xC7: case 0xC9: case 0xCA: case 0xCB: case 0xCD:
        case 0xCE: case 0xCF:
            jfree(j);
            free(j);
            snprintf(err, errlen, "%s", tr("this kind of JPEG image is not supported"));
            return -1;
        case 0xC4:
            if (read_dht(j, s, len) < 0)
                done = 1;
            break;
        case 0xDB:
            if (read_dqt(j, s, len) < 0)
                done = 1;
            break;
        case 0xDD:
            j->restart = len >= 2 ? s[0] << 8 | s[1] : 0;
            break;
        case 0xE1:
            if (j->orient == 1)
                j->orient = exif_orient(s, len);
            break;
        case 0xEE:
            if (len >= 12 && memcmp(s, "Adobe", 5) == 0)
                j->transform = s[11];
            break;
        case 0xDA:
            j->pos = pos;
            /* a scan with wrong data still leaves what it decoded */
            if (scan(j, s, len) == 0 || scans > 0)
                scans++;
            pos = j->pos > pos ? j->pos : pos;
            break;
        default:
            break;
        }
    }
    if (!j->nc || !scans)
        snprintf(err, errlen, "%s", tr("the image is damaged"));
    if (!j->nc || !scans || img_alloc(im, j->w, j->h, err, errlen) < 0) {
        jfree(j);
        free(j);
        return -1;
    }
    /* the samples of each component, then the colors */
    for (i = 0; i < j->nc; i++) {
        JComp *c = &j->c[i];
        size_t stride = (size_t)c->bw * 8;
        int bx, by;

        plane[i] = xmalloc(stride * (size_t)c->bh * 8);
        for (by = 0; by < c->bh; by++)
            for (bx = 0; bx < c->bw; bx++)
                idct(c->coef + ((size_t)by * (size_t)c->bw + (size_t)bx) * 64, j->q[c->tq],
                     plane[i] + (size_t)by * 8 * stride + (size_t)bx * 8, stride);
        free(c->coef);
        c->coef = NULL;
    }
    /* a smaller component is stretched from the centers of its samples (as libjpeg does) */
    for (i = 0; i < j->nc; i++) {
        up[i].x0 = xmalloc((size_t)j->w * 2 * sizeof(int));
        up[i].x1 = up[i].x0 + j->w;
        up[i].wx = xmalloc((size_t)j->w * sizeof(int));
        up[i].y0 = xmalloc((size_t)j->h * 2 * sizeof(int));
        up[i].y1 = up[i].y0 + j->h;
        up[i].wy = xmalloc((size_t)j->h * sizeof(int));
        stretch(j->w, j->c[i].h, j->hmax, up[i].x0, up[i].x1, up[i].wx);
        stretch(j->h, j->c[i].v, j->vmax, up[i].y0, up[i].y1, up[i].wy);
    }
    for (y = 0; y < j->h; y++)
        for (x = 0; x < j->w; x++) {
            unsigned char *o = im->px + ((size_t)y * (size_t)j->w + (size_t)x) * 4;
            int v[4] = { 0, 0, 0, 0 };

            for (i = 0; i < j->nc; i++) {
                const unsigned char *pl = plane[i];
                size_t st = (size_t)j->c[i].bw * 8;
                int x0 = up[i].x0[x], x1 = up[i].x1[x], y0 = up[i].y0[y], y1 = up[i].y1[y];
                long wx = up[i].wx[x], wy = up[i].wy[y];

                v[i] = (int)((((long)pl[(size_t)y0 * st + (size_t)x0] * (256 - wx) +
                               (long)pl[(size_t)y0 * st + (size_t)x1] * wx) * (256 - wy) +
                              ((long)pl[(size_t)y1 * st + (size_t)x0] * (256 - wx) +
                               (long)pl[(size_t)y1 * st + (size_t)x1] * wx) * wy + 32768) >> 16);
            }
            if (j->nc == 1) {
                o[0] = o[1] = o[2] = (unsigned char)v[0];
            } else if (j->nc == 3 && j->transform == 0) {
                o[0] = (unsigned char)v[0];
                o[1] = (unsigned char)v[1];
                o[2] = (unsigned char)v[2];
            } else {
                int yy = v[0], cb = v[1] - 128, cr = v[2] - 128;

                if (j->nc == 4 && j->transform == 0) {
                    o[0] = (unsigned char)v[0];
                    o[1] = (unsigned char)v[1];
                    o[2] = (unsigned char)v[2];
                } else {
                    o[0] = clamp((float)yy + 1.402f * (float)cr);
                    o[1] = clamp((float)yy - 0.344136f * (float)cb - 0.714136f * (float)cr);
                    o[2] = clamp((float)yy + 1.772f * (float)cb);
                }
                if (j->nc == 4) {
                    /* Adobe's CMYK is stored inverted: the color times K */
                    int k = v[3];

                    if (j->transform == 2) {
                        o[0] = (unsigned char)(255 - o[0]);
                        o[1] = (unsigned char)(255 - o[1]);
                        o[2] = (unsigned char)(255 - o[2]);
                    }
                    o[0] = (unsigned char)(o[0] * k / 255);
                    o[1] = (unsigned char)(o[1] * k / 255);
                    o[2] = (unsigned char)(o[2] * k / 255);
                }
            }
            o[3] = 255;
        }
    for (i = 0; i < 4; i++) {
        free(plane[i]);
        free(up[i].x0);
        free(up[i].wx);
        free(up[i].y0);
        free(up[i].wy);
    }
    orient(im, j->orient);
    jfree(j);
    free(j);
    return 0;
}
