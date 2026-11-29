#ifndef XTED_WRAP_H
#define XTED_WRAP_H

#include "buffer.h"

#include <stddef.h>

/* Soft wrap: a line wider than the pane goes on in the rows below, cut after a blank (a word
 * wider than the pane is cut where it has to). The rows after the first are indented like the
 * line, by at most half the width. Nothing is kept: a row is computed from the line when it is
 * needed. A width of 0 means no wrap: every line is one row, and the helpers below walk the
 * visible lines like those of fold.h. */

typedef struct {
    size_t from, to;            /* the bytes of the line in the row */
    size_t c0, c1;              /* display columns of from and to in the line */
    size_t indent;              /* blank columns drawn before it (rows after the first) */
    size_t k;                   /* row number in the line */
    int last;
} WrapSeg;

/* Row 0 of the line, and the one after g (0 when g is the last). */
void wrap_first(const Line *l, int w, int tabw, WrapSeg *g);
int wrap_step(const Line *l, int w, int tabw, WrapSeg *g);
size_t wrap_rows(const Line *l, int w, int tabw);
/* The row that shows byte x (the end of a row is the start of the next one), row k (the last
 * one if there are fewer). */
void wrap_find(const Line *l, int w, int tabw, size_t x, WrapSeg *g);
void wrap_nth(const Line *l, int w, int tabw, size_t k, WrapSeg *g);
/* The column of byte x inside its row, counting the indent; the byte at a column of the row
 * (never its end, except on the last row). */
size_t wrap_col(const Line *l, int tabw, const WrapSeg *g, size_t x);
size_t wrap_byte(const Line *l, int tabw, const WrapSeg *g, size_t col);

/* A row of the screen: line y (a visible one), its row k. */
typedef struct {
    size_t y, k;
} VPos;

/* p moved n rows down / up over the visible lines, clamped to the first / last row. */
void vpos_down(const Buffer *b, int w, int tabw, VPos *p, size_t n);
void vpos_up(const Buffer *b, int w, int tabw, VPos *p, size_t n);
/* Rows from a to b (b not before a), at most cap. */
size_t vpos_count(const Buffer *b, int w, int tabw, VPos a, VPos b2, size_t cap);
/* The row of the cursor (y, x). */
VPos vpos_of(const Buffer *b, int w, int tabw, size_t y, size_t x);

#endif
