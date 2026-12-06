#ifndef XTED_GFX_H
#define XTED_GFX_H

#include "util.h"

#include <stddef.h>

/* The graphics protocols of terminals (kitty, Sixel, iTerm2): which one the terminal has, from
 * its answers, and the images written in it. Nothing here writes to the terminal. */

enum { GFX_AUTO = 0, GFX_KITTY, GFX_SIXEL, GFX_ITERM, GFX_BLOCKS };

/* The questions, the last one answered by every terminal: kitty's (an image of one pixel), the
 * size of a cell in pixels, the device attributes. */
#define GFX_QUERY "\x1b_Gi=31,s=1,v=1,a=q,t=d,f=24;AAAA\x1b\\\x1b[16t\x1b[c"

typedef struct {
    int mode;           /* GFX_*: the "images =" setting */
    int found;          /* what the terminal has (GFX_KITTY…BLOCKS), 0 before it is known */
    int asked;          /* the questions went to the terminal; the answer has not come */
    int kitty;          /* kitty answered */
    int cw, ch;         /* the pixels of a cell, 0 when unknown */
    int term;           /* there is a terminal to ask (not in the tests) */
    int sized;          /* the size of a cell was asked */
} Gfx;

/* The protocol in use: the one of the setting, or the one found (half blocks until then). */
int gfx_proto(const Gfx *g);

/* The name of a setting ("auto", "kitty"…) and back: GFX_*, -1 if none. */
const char *gfx_name(int mode);
int gfx_parse(const char *s);
/* What the terminal has without asking it: blocks in tmux and screen (they do not pass images
 * on); -1 when it is to be asked. */
int gfx_preset(const char *tmux, const char *sty);
/* One answer of the terminal (or several, as term_query gives them): 1 when the protocol is
 * decided (the device attributes have come), else 0. term_program/lc_terminal are the
 * variables of iTerm2 and WezTerm. */
int gfx_reply(Gfx *g, const char *s, size_t n, const char *term_program,
              const char *lc_terminal);

/* An RGBA image of w x h written in a protocol; the pixels with alpha 0 are left as the
 * terminal has them. cols x rows are the cells it covers (iTerm2 and kitty fit it in them). */
void gfx_kitty(SBuf *o, const unsigned char *px, int w, int h, int id, int cols, int rows);
void gfx_sixel(SBuf *o, const unsigned char *px, int w, int h);
void gfx_iterm(SBuf *o, const unsigned char *px, int w, int h, int cols, int rows);
/* The PNG of an RGBA image (not compressed): for iTerm2. */
void gfx_png(SBuf *o, const unsigned char *px, int w, int h);

#endif
