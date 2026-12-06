#include "image.h"
#include "i18n.h"
#include "util.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---- inflate (RFC 1951) ---------------------------------------------------------------------- */

typedef struct {
    const unsigned char *in;
    size_t n, pos;
    unsigned long buf;
    int cnt;
    unsigned char *out;
    size_t cap, len;
    int err;
} Inf;

/* A canonical Huffman code: how many codes of each length, the symbols in code order, and a
 * table for the codes of at most 9 bits (length << 10 | symbol, 0 for longer ones). */
typedef struct {
    unsigned short count[16], sym[288], fast[512];
} Huff;

static int need(Inf *s, int n)
{
    while (s->cnt < n) {
        if (s->pos >= s->n)
            return 0;
        s->buf |= (unsigned long)s->in[s->pos++] << s->cnt;
        s->cnt += 8;
    }
    return 1;
}

static unsigned getbits(Inf *s, int n)
{
    unsigned v;

    if (!need(s, n)) {
        s->err = 1;
        return 0;
    }
    v = (unsigned)(s->buf & ((1UL << n) - 1));
    s->buf >>= n;
    s->cnt -= n;
    return v;
}

static int build(Huff *h, const unsigned char *len, int n)
{
    int offs[16], i, l, left = 1, code = 0, k = 0;

    memset(h->count, 0, sizeof h->count);
    memset(h->fast, 0, sizeof h->fast);
    for (i = 0; i < n; i++)
        h->count[len[i]]++;
    h->count[0] = 0;
    for (l = 1; l < 16; l++) {
        left = (left << 1) - h->count[l];
        if (left < 0)
            return -1;                      /* more codes than the lengths allow */
    }
    offs[1] = 0;
    for (l = 1; l < 15; l++)
        offs[l + 1] = offs[l] + h->count[l];
    for (i = 0; i < n; i++)
        if (len[i])
            h->sym[offs[len[i]]++] = (unsigned short)i;
    /* the codes, read from the low bit: reversed in the table */
    for (l = 1; l <= 9; l++) {
        int j;

        for (j = 0; j < h->count[l]; j++, k++, code++) {
            int rev = 0, b, f;

            for (b = 0; b < l; b++)
                rev |= ((code >> b) & 1) << (l - 1 - b);
            for (f = rev; f < 512; f += 1 << l)
                h->fast[f] = (unsigned short)(l << 10 | h->sym[k]);
        }
        code <<= 1;
    }
    return 0;
}

static int decode(Inf *s, const Huff *h)
{
    int code = 0, first = 0, index = 0, l;

    need(s, 9);                             /* near the end there may be fewer */
    if (s->cnt > 0) {
        unsigned e = h->fast[s->buf & 511];
        int el = (int)(e >> 10);

        if (el && el <= s->cnt) {
            s->buf >>= el;
            s->cnt -= el;
            return (int)(e & 1023);
        }
    }
    for (l = 1; l < 16; l++) {
        int count;

        code |= (int)getbits(s, 1);
        if (s->err)
            return -1;
        count = h->count[l];
        if (code - count < first)
            return h->sym[index + (code - first)];
        index += count;
        first = (first + count) << 1;
        code <<= 1;
    }
    return -1;
}

static const unsigned short lbase[29] = {
    3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31, 35, 43, 51, 59, 67, 83, 99, 115,
    131, 163, 195, 227, 258
};
static const unsigned char lextra[29] = {
    0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0
};
static const unsigned short dbase[30] = {
    1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193, 257, 385, 513, 769, 1025, 1537,
    2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577
};
static const unsigned char dextra[30] = {
    0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13,
    13
};

/* The symbols of a block, until its end: 0, 1 when the output is full, -1 on wrong data. */
static int codes(Inf *s, const Huff *lc, const Huff *dc)
{
    for (;;) {
        int sym = decode(s, lc);

        if (sym < 0)
            return -1;
        if (sym < 256) {
            if (s->len >= s->cap)
                return 1;
            s->out[s->len++] = (unsigned char)sym;
        } else if (sym == 256) {
            return 0;
        } else {
            size_t len, dist;

            sym -= 257;
            if (sym >= 29)
                return -1;
            len = lbase[sym] + getbits(s, lextra[sym]);
            sym = decode(s, dc);
            if (sym < 0 || sym >= 30)
                return -1;
            dist = dbase[sym] + getbits(s, dextra[sym]);
            if (s->err || dist > s->len)
                return -1;
            while (len-- > 0) {
                if (s->len >= s->cap)
                    return 1;
                s->out[s->len] = s->out[s->len - dist];
                s->len++;
            }
        }
    }
}

/* Inflates the n bytes at in into out (cap bytes at most): the bytes made, or -1. */
static long inflate_raw(const unsigned char *in, size_t n, unsigned char *out, size_t cap)
{
    static const unsigned char order[19] = {
        16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15
    };
    Inf s;
    Huff *lc = xmalloc(sizeof *lc), *dc = xmalloc(sizeof *dc);
    int last = 0, r = 0;

    memset(&s, 0, sizeof s);
    s.in = in;
    s.n = n;
    s.out = out;
    s.cap = cap;
    while (!last && r == 0) {
        unsigned type;

        last = (int)getbits(&s, 1);
        type = getbits(&s, 2);
        if (s.err) {
            r = -1;
            break;
        }
        if (type == 0) {
            unsigned len, nlen;

            s.buf >>= s.cnt & 7;            /* to the next byte */
            s.cnt -= s.cnt & 7;
            len = getbits(&s, 16);
            nlen = getbits(&s, 16);
            if (s.err || len != (~nlen & 0xFFFF)) {
                r = -1;
                break;
            }
            while (len > 0 && s.cnt >= 8 && s.len < s.cap) {
                s.out[s.len++] = (unsigned char)getbits(&s, 8);
                len--;
            }
            while (len > 0 && s.len < s.cap) {
                if (s.pos >= s.n) {
                    r = -1;
                    break;
                }
                s.out[s.len++] = s.in[s.pos++];
                len--;
            }
            if (s.len >= s.cap)
                r = 1;
        } else if (type == 1) {
            unsigned char l[320];
            int i;

            for (i = 0; i < 288; i++)
                l[i] = (unsigned char)(i < 144 ? 8 : i < 256 ? 9 : i < 280 ? 7 : 8);
            build(lc, l, 288);
            for (i = 0; i < 30; i++)
                l[i] = 5;
            build(dc, l, 30);
            r = codes(&s, lc, dc);
        } else if (type == 2) {
            unsigned char l[320];
            unsigned nlen, ndist, ncode, i;

            nlen = getbits(&s, 5) + 257;
            ndist = getbits(&s, 5) + 1;
            ncode = getbits(&s, 4) + 4;
            memset(l, 0, sizeof l);
            for (i = 0; i < ncode; i++)
                l[order[i]] = (unsigned char)getbits(&s, 3);
            if (s.err || nlen > 286 || ndist > 30 || build(lc, l, 19) < 0) {
                r = -1;
                break;
            }
            for (i = 0; i < nlen + ndist;) {
                int sym = decode(&s, lc), rep = 0;
                unsigned char v = 0;

                if (sym < 0) {
                    r = -1;
                    break;
                }
                if (sym < 16) {
                    l[i++] = (unsigned char)sym;
                    continue;
                }
                if (sym == 16) {
                    if (i == 0) {
                        r = -1;
                        break;
                    }
                    v = l[i - 1];
                    rep = 3 + (int)getbits(&s, 2);
                } else if (sym == 17) {
                    rep = 3 + (int)getbits(&s, 3);
                } else {
                    rep = 11 + (int)getbits(&s, 7);
                }
                if (i + (unsigned)rep > nlen + ndist) {
                    r = -1;
                    break;
                }
                while (rep-- > 0)
                    l[i++] = v;
            }
            if (r < 0 || s.err || build(lc, l, (int)nlen) < 0 ||
                build(dc, l + nlen, (int)ndist) < 0) {
                r = -1;
                break;
            }
            r = codes(&s, lc, dc);
        } else {
            r = -1;
        }
    }
    free(lc);
    free(dc);
    return r < 0 && s.len == 0 ? -1 : (long)s.len;
}

/* ---- PNG ------------------------------------------------------------------------------------- */

static unsigned long be32(const unsigned char *p)
{
    return (unsigned long)p[0] << 24 | (unsigned long)p[1] << 16 | (unsigned long)p[2] << 8 | p[3];
}

static int paeth(int a, int b, int c)
{
    int p = a + b - c, pa = abs(p - a), pb = abs(p - b), pc = abs(p - c);

    return pa <= pb && pa <= pc ? a : pb <= pc ? b : c;
}

/* The rows of a pass (h of them, rb bytes each after the filter byte), filters undone in place;
 * -1 for a filter not known. */
static int unfilter(unsigned char *p, size_t h, size_t rb, size_t bpp)
{
    size_t y, x;
    unsigned char *prev = NULL;

    for (y = 0; y < h; y++) {
        unsigned char f = p[0], *r = p + 1;

        for (x = 0; x < rb; x++) {
            int a = x >= bpp ? r[x - bpp] : 0, b = prev ? prev[x] : 0;
            int c = prev && x >= bpp ? prev[x - bpp] : 0;

            switch (f) {
            case 0: break;
            case 1: r[x] = (unsigned char)(r[x] + a); break;
            case 2: r[x] = (unsigned char)(r[x] + b); break;
            case 3: r[x] = (unsigned char)(r[x] + ((a + b) >> 1)); break;
            case 4: r[x] = (unsigned char)(r[x] + paeth(a, b, c)); break;
            default: return -1;
            }
        }
        prev = r;
        p += rb + 1;
    }
    return 0;
}

/* Sample i of a row of depth-bit samples (16 bits: the whole value). */
static unsigned sample(const unsigned char *r, size_t i, int depth)
{
    switch (depth) {
    case 16: return (unsigned)r[i * 2] << 8 | r[i * 2 + 1];
    case 8: return r[i];
    default: {
        size_t bit = i * (size_t)depth;

        return (r[bit / 8] >> (8 - depth - (int)(bit % 8))) & ((1u << depth) - 1);
    }
    }
}

int img_png(Image *im, const unsigned char *p, size_t n, char *err, size_t errlen)
{
    static const int sx[7] = { 0, 4, 0, 2, 0, 1, 0 }, sy[7] = { 0, 0, 4, 0, 2, 0, 1 };
    static const int dx[7] = { 8, 8, 4, 4, 2, 2, 1 }, dy[7] = { 8, 8, 8, 4, 4, 2, 2 };
    unsigned long w = 0, h = 0;
    int depth = 0, ctype = -1, inter = 0, ch, pass, npass;
    unsigned char pal[256 * 4];
    size_t npal = 0, pos = 8, idn = 0, idcap = 0, raw = 0, k;
    unsigned char *idat = NULL, *buf, *q;
    unsigned trns[3];
    int has_trns = 0;
    long got;

    memset(pal, 255, sizeof pal);
    while (pos + 12 <= n) {
        unsigned long len = be32(p + pos);
        const unsigned char *t = p + pos + 4, *d = p + pos + 8;

        if (len > n - pos - 12)
            break;                          /* cut short: what came before it */
        if (memcmp(t, "IHDR", 4) == 0 && len >= 13) {
            w = be32(d);
            h = be32(d + 4);
            depth = d[8];
            ctype = d[9];
            inter = d[12];
        } else if (memcmp(t, "PLTE", 4) == 0) {
            for (npal = 0; npal < 256 && npal * 3 + 2 < len; npal++) {
                pal[npal * 4] = d[npal * 3];
                pal[npal * 4 + 1] = d[npal * 3 + 1];
                pal[npal * 4 + 2] = d[npal * 3 + 2];
            }
        } else if (memcmp(t, "tRNS", 4) == 0) {
            if (ctype == 3) {
                for (k = 0; k < len && k < 256; k++)
                    pal[k * 4 + 3] = d[k];
            } else if (ctype == 0 && len >= 2) {
                trns[0] = (unsigned)d[0] << 8 | d[1];
                has_trns = 1;
            } else if (ctype == 2 && len >= 6) {
                for (k = 0; k < 3; k++)
                    trns[k] = (unsigned)d[k * 2] << 8 | d[k * 2 + 1];
                has_trns = 1;
            }
        } else if (memcmp(t, "IDAT", 4) == 0) {
            if (idn + len > idcap) {
                idcap = (idn + len) * 2;
                idat = xrealloc(idat, idcap);
            }
            memcpy(idat + idn, d, len);
            idn += len;
        } else if (memcmp(t, "IEND", 4) == 0) {
            break;
        }
        pos += 12 + len;
    }
    ch = ctype == 0 ? 1 : ctype == 2 ? 3 : ctype == 3 ? 1 : ctype == 4 ? 2 : ctype == 6 ? 4 : 0;
    if (!ch || idn < 2 || (depth != 1 && depth != 2 && depth != 4 && depth != 8 && depth != 16) ||
        ((ctype == 2 || ctype == 4 || ctype == 6) && depth < 8) || (ctype == 3 && depth > 8) ||
        (idat[0] & 0x0F) != 8) {
        free(idat);
        snprintf(err, errlen, "%s", tr("the image is damaged"));
        return -1;
    }
    if (img_alloc(im, (long)(w > 65535 ? 0 : w), (long)(h > 65535 ? 0 : h), err, errlen) < 0) {
        free(idat);
        return -1;
    }
    npass = inter ? 7 : 1;
    for (pass = 0; pass < npass; pass++) {
        size_t pw = inter ? (w > (unsigned long)sx[pass] ? (w - sx[pass] + dx[pass] - 1) / dx[pass]
                                                          : 0) : w;
        size_t ph = inter ? (h > (unsigned long)sy[pass] ? (h - sy[pass] + dy[pass] - 1) / dy[pass]
                                                          : 0) : h;

        if (pw && ph)
            raw += ph * (1 + (pw * (size_t)ch * (size_t)depth + 7) / 8);
    }
    buf = xmalloc(raw ? raw : 1);
    memset(buf, 0, raw ? raw : 1);
    got = inflate_raw(idat + 2, idn - 2, buf, raw);
    free(idat);
    if (got < 0) {
        free(buf);
        image_free(im);
        snprintf(err, errlen, "%s", tr("the image is damaged"));
        return -1;
    }
    /* a stream cut short leaves the rest as zeros: shown as far as it goes */
    q = buf;
    for (pass = 0; pass < npass; pass++) {
        size_t pw = inter ? (w > (unsigned long)sx[pass] ? (w - sx[pass] + dx[pass] - 1) / dx[pass]
                                                          : 0) : w;
        size_t ph = inter ? (h > (unsigned long)sy[pass] ? (h - sy[pass] + dy[pass] - 1) / dy[pass]
                                                          : 0) : h;
        size_t rb = (pw * (size_t)ch * (size_t)depth + 7) / 8, bpp = (size_t)ch * depth / 8, y, x;

        if (!pw || !ph)
            continue;
        if (unfilter(q, ph, rb, bpp ? bpp : 1) < 0)
            break;
        for (y = 0; y < ph; y++) {
            const unsigned char *r = q + y * (rb + 1) + 1;
            size_t oy = inter ? sy[pass] + y * dy[pass] : y;

            for (x = 0; x < pw; x++) {
                size_t ox = inter ? sx[pass] + x * dx[pass] : x;
                unsigned char *o = im->px + (oy * w + ox) * 4;
                unsigned v[4];
                int c;

                for (c = 0; c < ch; c++)
                    v[c] = sample(r, x * (size_t)ch + (size_t)c, depth);
                if (ctype == 3) {
                    memcpy(o, pal + (v[0] < 256 ? v[0] : 0) * 4, 4);
                    continue;
                }
                /* to 8 bits: the high byte of 16, the low depths stretched */
                for (c = 0; c < ch; c++) {
                    unsigned s = v[c];

                    v[c] = depth == 16 ? s >> 8 : depth == 8 ? s : s * 255 / ((1u << depth) - 1);
                }
                if (ctype == 0 || ctype == 4) {
                    o[0] = o[1] = o[2] = (unsigned char)v[0];
                    o[3] = ctype == 4 ? (unsigned char)v[1] : 255;
                    if (has_trns && sample(r, x, depth) == trns[0])
                        o[3] = 0;
                } else {
                    o[0] = (unsigned char)v[0];
                    o[1] = (unsigned char)v[1];
                    o[2] = (unsigned char)v[2];
                    o[3] = ctype == 6 ? (unsigned char)v[3] : 255;
                    if (has_trns && sample(r, x * 3, depth) == trns[0] &&
                        sample(r, x * 3 + 1, depth) == trns[1] &&
                        sample(r, x * 3 + 2, depth) == trns[2])
                        o[3] = 0;
                }
            }
        }
        q += ph * (rb + 1);
    }
    free(buf);
    return 0;
}
