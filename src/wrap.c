#include "wrap.h"
#include "fold.h"
#include "utf8.h"

#include <string.h>

static int blank(char c)
{
    return c == ' ' || c == '\t';
}

/* The blank columns of the rows after the first: the line's own indentation and the mark of a
 * list or quote ("- ", "* ", "+ ", "1. ", "2) ", "> "), so that the item's text stays aligned;
 * at most half the width. */
static size_t cont_indent(const Line *l, int w, int tabw)
{
    size_t i = 0, m;

    while (i < l->len && blank(l->s[i]))
        i++;
    if (i == l->len)
        return 0;
    m = i;
    if (strchr("-*+>", l->s[m]) && m + 1 < l->len && l->s[m + 1] == ' ') {
        m += 2;
    } else {
        while (m < l->len && m - i < 9 && l->s[m] >= '0' && l->s[m] <= '9')
            m++;
        if (m > i && m + 1 < l->len && (l->s[m] == '.' || l->s[m] == ')') && l->s[m + 1] == ' ')
            m += 2;
        else
            m = i;
    }
    while (m > i && m < l->len && blank(l->s[m]))
        m++;
    i = m;
    i = utf8_cols(l->s, l->len, i, tabw);
    return i > (size_t)w / 2 ? (size_t)w / 2 : i;
}

/* The row of the line that starts at byte from (column c0) with indent blank columns before. */
static void cut(const Line *l, int w, int tabw, size_t from, size_t c0, size_t indent, WrapSeg *g)
{
    size_t avail = (size_t)w > indent ? (size_t)w - indent : 1;
    size_t i = from, col = c0, brk = from, brkc = c0;

    g->from = from;
    g->c0 = c0;
    g->indent = indent;
    g->last = 0;
    while (i < l->len) {
        uint32_t cp;
        int n = utf8_decode(l->s + i, l->len - i, &cp);
        size_t cw = (size_t)char_cols(cp, col, tabw);

        if (col + cw > c0 + avail && i > from) {
            if (blank(l->s[i])) {
                /* blanks hang past the edge: the next row starts with the word */
                while (i < l->len && blank(l->s[i])) {
                    col += (size_t)char_cols((uint32_t)(unsigned char)l->s[i], col, tabw);
                    i++;
                }
                brk = i;
                brkc = col;
            } else if (brk == from) {
                brk = i;            /* no blank in the row: the word is cut */
                brkc = col;
            }
            g->to = brk;
            g->c1 = brkc;
            g->last = brk >= l->len;
            return;
        }
        i += (size_t)n;
        col += cw;
        if (cp == ' ' || cp == '\t') {
            brk = i;
            brkc = col;
        }
    }
    g->to = l->len;
    g->c1 = col;
    g->last = 1;
}

void wrap_first(const Line *l, int w, int tabw, WrapSeg *g)
{
    g->k = 0;
    if (w <= 0) {
        g->from = g->c0 = g->indent = 0;
        g->to = l->len;
        g->c1 = utf8_cols(l->s, l->len, l->len, tabw);
        g->last = 1;
        return;
    }
    cut(l, w, tabw, 0, 0, 0, g);
}

int wrap_step(const Line *l, int w, int tabw, WrapSeg *g)
{
    size_t k = g->k;

    if (g->last)
        return 0;
    cut(l, w, tabw, g->to, g->c1, cont_indent(l, w, tabw), g);
    g->k = k + 1;
    return 1;
}

size_t wrap_rows(const Line *l, int w, int tabw)
{
    WrapSeg g;
    size_t n = 1;

    if (w <= 0)
        return 1;
    wrap_first(l, w, tabw, &g);
    while (wrap_step(l, w, tabw, &g))
        n++;
    return n;
}

void wrap_find(const Line *l, int w, int tabw, size_t x, WrapSeg *g)
{
    wrap_first(l, w, tabw, g);
    while (!g->last && x >= g->to) {
        WrapSeg nx = *g;

        if (!wrap_step(l, w, tabw, &nx))
            break;
        *g = nx;
    }
}

void wrap_nth(const Line *l, int w, int tabw, size_t k, WrapSeg *g)
{
    wrap_first(l, w, tabw, g);
    while (g->k < k && wrap_step(l, w, tabw, g))
        ;
}

size_t wrap_col(const Line *l, int tabw, const WrapSeg *g, size_t x)
{
    size_t c = utf8_cols(l->s, l->len, x, tabw);

    return (c > g->c0 ? c - g->c0 : 0) + g->indent;
}

size_t wrap_byte(const Line *l, int tabw, const WrapSeg *g, size_t col)
{
    size_t b;

    if (col < g->indent)
        col = g->indent;
    b = utf8_byte_at_col(l->s, l->len, g->c0 + col - g->indent, tabw);
    if (b < g->from)
        b = g->from;
    if (!g->last && b >= g->to)
        b = g->to > g->from ? utf8_prev(l->s, g->to) : g->from;
    if (b > l->len)
        b = l->len;
    return b;
}

void vpos_down(const Buffer *b, int w, int tabw, VPos *p, size_t n)
{
    size_t rows = wrap_rows(&b->lines[p->y], w, tabw);

    while (n > 0) {
        if (p->k + 1 < rows) {
            size_t step = rows - 1 - p->k < n ? rows - 1 - p->k : n;

            p->k += step;
            n -= step;
            continue;
        }
        {
            size_t nx = fold_next(b, p->y);

            if (nx >= b->nlines)
                return;
            p->y = nx;
            p->k = 0;
            rows = wrap_rows(&b->lines[nx], w, tabw);
            n--;
        }
    }
}

void vpos_up(const Buffer *b, int w, int tabw, VPos *p, size_t n)
{
    while (n > 0) {
        if (p->k > 0) {
            size_t step = p->k < n ? p->k : n;

            p->k -= step;
            n -= step;
            continue;
        }
        if (p->y == 0)
            return;
        if (w <= 0) {
            /* every line is one row: the walk of fold.h */
            p->y = fold_back(b, p->y, n);
            return;
        }
        p->y = fold_prev(b, p->y);
        p->k = wrap_rows(&b->lines[p->y], w, tabw) - 1;
        n--;
    }
}

size_t vpos_count(const Buffer *b, int w, int tabw, VPos a, VPos b2, size_t cap)
{
    size_t n = 0;

    if (w <= 0) {
        n = fold_count(b, a.y, b2.y);
        return n < cap ? n : cap;
    }
    while (n < cap && (a.y < b2.y || (a.y == b2.y && a.k < b2.k))) {
        VPos before = a;

        vpos_down(b, w, tabw, &a, 1);
        if (a.y == before.y && a.k == before.k)
            break;
        n++;
    }
    return n;
}

VPos vpos_of(const Buffer *b, int w, int tabw, size_t y, size_t x)
{
    VPos p;
    WrapSeg g;

    p.y = y;
    p.k = 0;
    if (w > 0 && y < b->nlines) {
        wrap_find(&b->lines[y], w, tabw, x, &g);
        p.k = g.k;
    }
    return p;
}
