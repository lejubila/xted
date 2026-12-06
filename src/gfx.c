#include "gfx.h"
#include "clip.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char *const names[] = { "auto", "kitty", "sixel", "iterm", "blocks" };

const char *gfx_name(int mode)
{
    return mode >= 0 && mode <= GFX_BLOCKS ? names[mode] : names[0];
}

int gfx_parse(const char *s)
{
    int i;

    for (i = 0; i <= GFX_BLOCKS; i++)
        if (strcmp(s, names[i]) == 0)
            return i;
    return -1;
}

int gfx_proto(const Gfx *g)
{
    if (g->mode != GFX_AUTO)
        return g->mode;
    return g->found ? g->found : GFX_BLOCKS;
}

int gfx_preset(const char *tmux, const char *sty)
{
    if ((tmux && *tmux) || (sty && *sty))
        return GFX_BLOCKS;
    return -1;
}

/* The number at *p, moving past it; -1 when there is none. */
static long number(const char **p, const char *end)
{
    long v = -1;

    while (*p < end && **p >= '0' && **p <= '9') {
        v = (v < 0 ? 0 : v * 10) + (**p - '0');
        if (v > 100000)
            v = 100000;
        (*p)++;
    }
    return v;
}

int gfx_reply(Gfx *g, const char *s, size_t n, const char *term_program,
              const char *lc_terminal)
{
    const char *p = s, *end = s + n;
    int done = 0;

    while (p < end) {
        if (end - p >= 3 && p[0] == 27 && p[1] == '_' && p[2] == 'G') {
            /* kitty: "ESC _ G i=31;OK ESC \" */
            const char *q = p + 3;

            while (q < end && *q != 27 && *q != ';')
                q++;
            if (end - q >= 3 && memcmp(q, ";OK", 3) == 0)
                g->kitty = 1;
            p = q;
        } else if (end - p >= 3 && p[0] == 27 && p[1] == '[' && p[2] == '?') {
            /* the device attributes: 4 among them is Sixel */
            int sixel = 0;

            p += 3;
            while (p < end && *p != 'c') {
                long v = number(&p, end);

                if (v == 4)
                    sixel = 1;
                if (p < end && *p != 'c')
                    p++;
            }
            if (g->kitty)
                g->found = GFX_KITTY;
            else if (sixel)
                g->found = GFX_SIXEL;
            else if ((term_program && (strcmp(term_program, "iTerm.app") == 0 ||
                                       strcmp(term_program, "WezTerm") == 0 ||
                                       strcmp(term_program, "mintty") == 0)) ||
                     (lc_terminal && strcmp(lc_terminal, "iTerm2") == 0))
                g->found = GFX_ITERM;
            else
                g->found = GFX_BLOCKS;
            g->asked = 0;
            done = 1;
        } else if (end - p >= 4 && p[0] == 27 && p[1] == '[' && p[2] == '6' && p[3] == ';') {
            /* a cell: "ESC [ 6 ; height ; width t" */
            long h, w;

            p += 4;
            h = number(&p, end);
            if (p < end && *p == ';') {
                p++;
                w = number(&p, end);
                if (p < end && *p == 't' && h > 0 && w > 0 && h < 1000 && w < 1000) {
                    g->cw = (int)w;
                    g->ch = (int)h;
                }
            }
        } else {
            p++;
        }
    }
    return done;
}

/* ---- kitty ---------------------------------------------------------------------------------- */

void gfx_kitty(SBuf *o, const unsigned char *px, int w, int h, int id, int cols, int rows)
{
    size_t n = (size_t)w * (size_t)h * 4, len, i;
    char *b = xmalloc((n + 2) / 3 * 4 + 1);

    len = base64_encode((const char *)px, n, b);
    /* the cursor stays (C=1); the pixels fill cols x rows cells */
    for (i = 0; i < len || i == 0; i += 4096) {
        size_t k = len - i < 4096 ? len - i : 4096;
        int more = i + k < len;

        if (i == 0)
            sbuf_addf(o, "\x1b_Ga=T,f=32,s=%d,v=%d,i=%d,c=%d,r=%d,q=2,C=1,m=%d;", w, h, id, cols,
                      rows, more);
        else
            sbuf_addf(o, "\x1b_Gm=%d;", more);
        sbuf_add(o, b + i, k);
        sbuf_adds(o, "\x1b\\");
        if (!more)
            break;
    }
    free(b);
}

/* ---- Sixel ---------------------------------------------------------------------------------- */

/* A fixed palette of 6 x 7 x 6 colors (the eye tells greens apart best), with ordered
 * dithering: the same colors for every image, nothing to count. */
#define SX_R 6
#define SX_G 7
#define SX_B 6
#define SX_N (SX_R * SX_G * SX_B)

static const unsigned char bayer[4][4] = {
    { 0, 8, 2, 10 }, { 12, 4, 14, 6 }, { 3, 11, 1, 9 }, { 15, 7, 13, 5 }
};

static int level(int v, int levels, int t)
{
    int q = (v * (levels - 1) * 16 + t * 255 + 127) / (255 * 16);

    return q < levels - 1 ? q : levels - 1;
}

/* count times the sixel c, as a repeat when it is shorter */
static void sx_run(SBuf *o, int c, int count)
{
    char ch = (char)(63 + c);

    if (count > 3) {
        sbuf_addf(o, "!%d%c", count, ch);
    } else {
        while (count-- > 0)
            sbuf_add(o, &ch, 1);
    }
}

void gfx_sixel(SBuf *o, const unsigned char *px, int w, int h)
{
    short *ix = xmalloc((size_t)w * 6 * sizeof *ix);
    unsigned char used[SX_N];
    int list[SX_N];
    int r, g, b, y0;

    /* P2 = 1: the pixels not painted stay as they are */
    sbuf_addf(o, "\x1bP0;1;0q\"1;1;%d;%d", w, h);
    for (r = 0; r < SX_R; r++)
        for (g = 0; g < SX_G; g++)
            for (b = 0; b < SX_B; b++)
                sbuf_addf(o, "#%d;2;%d;%d;%d", (r * SX_G + g) * SX_B + b, r * 100 / (SX_R - 1),
                          g * 100 / (SX_G - 1), b * 100 / (SX_B - 1));
    for (y0 = 0; y0 < h; y0 += 6) {
        int rows = h - y0 < 6 ? h - y0 : 6, nl = 0, k, x, y;

        memset(used, 0, sizeof used);
        for (y = 0; y < 6; y++)
            for (x = 0; x < w; x++) {
                const unsigned char *p = px + ((size_t)(y0 + y) * (size_t)w + (size_t)x) * 4;
                int t, c;

                if (y >= rows || p[3] < 128) {
                    ix[y * w + x] = -1;
                    continue;
                }
                t = bayer[(y0 + y) & 3][x & 3];
                c = (level(p[0], SX_R, t) * SX_G + level(p[1], SX_G, t)) * SX_B +
                    level(p[2], SX_B, t);
                ix[y * w + x] = (short)c;
                if (!used[c]) {
                    used[c] = 1;
                    list[nl++] = c;
                }
            }
        for (k = 0; k < nl; k++) {
            int c = list[k], last = -1, count = 0, zeros = 0;

            sbuf_addf(o, "#%d", c);
            for (x = 0; x < w; x++) {
                int bits = 0;

                for (y = 0; y < rows; y++)
                    if (ix[y * w + x] == c)
                        bits |= 1 << y;
                if (bits == last) {
                    count++;
                    continue;
                }
                if (last == 0) {
                    zeros = count;          /* written only if something follows */
                } else if (last > 0) {
                    if (zeros)
                        sx_run(o, 0, zeros);
                    zeros = 0;
                    sx_run(o, last, count);
                }
                last = bits;
                count = 1;
            }
            if (last > 0) {
                if (zeros)
                    sx_run(o, 0, zeros);
                sx_run(o, last, count);
            }
            sbuf_adds(o, k + 1 < nl ? "$" : "");
        }
        sbuf_adds(o, "-");
    }
    sbuf_adds(o, "\x1b\\");
    free(ix);
}

/* ---- PNG and iTerm2 ------------------------------------------------------------------------- */

static unsigned long crc_table[256];

static unsigned long crc32_of(unsigned long crc, const unsigned char *p, size_t n)
{
    size_t i;

    if (!crc_table[1]) {
        unsigned long c;
        int k, j;

        for (k = 0; k < 256; k++) {
            c = (unsigned long)k;
            for (j = 0; j < 8; j++)
                c = c & 1 ? 0xEDB88320UL ^ (c >> 1) : c >> 1;
            crc_table[k] = c;
        }
    }
    crc ^= 0xFFFFFFFFUL;
    for (i = 0; i < n; i++)
        crc = crc_table[(crc ^ p[i]) & 0xFF] ^ (crc >> 8);
    return crc ^ 0xFFFFFFFFUL;
}

static void be32(SBuf *o, unsigned long v)
{
    char b[4];

    b[0] = (char)(v >> 24 & 0xFF);
    b[1] = (char)(v >> 16 & 0xFF);
    b[2] = (char)(v >> 8 & 0xFF);
    b[3] = (char)(v & 0xFF);
    sbuf_add(o, b, 4);
}

static void chunk(SBuf *o, const char *type, const unsigned char *d, size_t n)
{
    unsigned long crc = crc32_of(0, (const unsigned char *)type, 4);

    be32(o, (unsigned long)n);
    sbuf_add(o, type, 4);
    sbuf_add(o, (const char *)d, n);
    be32(o, crc32_of(crc, d, n));
}

void gfx_png(SBuf *o, const unsigned char *px, int w, int h)
{
    SBuf z = SBUF_INIT;
    size_t row = (size_t)w * 4 + 1, total = row * (size_t)h, done = 0;
    unsigned long a = 1, b = 0;
    unsigned char hdr[13];
    int y = 0;
    size_t x = 0;

    /* zlib with stored blocks: the rows, each after its filter byte 0 */
    sbuf_add(&z, "\x78\x01", 2);
    while (done < total) {
        size_t k = total - done < 65535 ? total - done : 65535, i;
        char bh[5];

        bh[0] = (char)(done + k == total);
        bh[1] = (char)(k & 0xFF);
        bh[2] = (char)(k >> 8);
        bh[3] = (char)(~k & 0xFF);
        bh[4] = (char)(~k >> 8 & 0xFF);
        sbuf_add(&z, bh, 5);
        for (i = 0; i < k; i++) {
            unsigned char c = x == 0 ? 0 : px[(size_t)y * (size_t)w * 4 + x - 1];

            sbuf_add(&z, (const char *)&c, 1);
            a = (a + c) % 65521;
            b = (b + a) % 65521;
            if (++x == row) {
                x = 0;
                y++;
            }
        }
        done += k;
    }
    be32(&z, b << 16 | a);
    sbuf_add(o, "\x89PNG\r\n\x1a\n", 8);
    hdr[0] = (unsigned char)(w >> 24);
    hdr[1] = (unsigned char)(w >> 16);
    hdr[2] = (unsigned char)(w >> 8);
    hdr[3] = (unsigned char)w;
    hdr[4] = (unsigned char)(h >> 24);
    hdr[5] = (unsigned char)(h >> 16);
    hdr[6] = (unsigned char)(h >> 8);
    hdr[7] = (unsigned char)h;
    hdr[8] = 8;                     /* 8 bits, RGBA, the rest 0 */
    hdr[9] = 6;
    hdr[10] = hdr[11] = hdr[12] = 0;
    chunk(o, "IHDR", hdr, sizeof hdr);
    chunk(o, "IDAT", (const unsigned char *)z.p, z.len);
    chunk(o, "IEND", (const unsigned char *)"", 0);
    sbuf_free(&z);
}

void gfx_iterm(SBuf *o, const unsigned char *px, int w, int h, int cols, int rows)
{
    SBuf png = SBUF_INIT;
    char *b;
    size_t len;

    gfx_png(&png, px, w, h);
    b = xmalloc((png.len + 2) / 3 * 4 + 1);
    len = base64_encode(png.p, png.len, b);
    sbuf_addf(o, "\x1b]1337;File=inline=1;size=%zu;width=%d;height=%d;preserveAspectRatio=0:",
              png.len, cols, rows);
    sbuf_add(o, b, len);
    sbuf_adds(o, "\x07");
    free(b);
    sbuf_free(&png);
}
