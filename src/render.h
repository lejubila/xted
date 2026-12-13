#ifndef XTED_RENDER_H
#define XTED_RENDER_H

#include "md.h"
#include "term.h"
#include "util.h"

#include <stddef.h>

struct Doc;
struct Editor;
struct Win;

/* Remembers what each screen row currently shows, so that a frame only
 * rewrites the rows that changed. */
typedef struct Render Render;

Render *render_create(void);
void render_free(Render *r);
/* Forget the screen contents: the next frame clears and redraws all. */
void render_invalidate(Render *r);
/* The tab under screen column x of the tab bar, or (size_t)-1. */
size_t render_tab_at(const struct Editor *e, int x);
/* Rows taken by the picker, query line included. */
int render_picker_height(const struct Editor *e);
/* Whether the name of entry i of the file browser is shortened (with "…") on screen. */
int render_tree_cut(const struct Editor *e, size_t i);
/* Draws the editor state with a single write(); no-op if nothing changed. */
void render_frame(Render *r, const struct Editor *e);

/* The Markdown preview m of text b as lines for a terminal or a file (xted --cat): with styled,
 * the colours of the theme (as far as e->color_depth goes) and bold, italic and underline;
 * the normal text and the background stay the terminal's, but for the code blocks. */
void render_md_print(SBuf *o, const struct Editor *e, const MdPreview *m, const Buffer *b,
                     int styled);
/* The text of d as lines for a terminal or a file (xted --cat of a source): with styled, the
 * colours of its language in the theme and the tabs as spaces (d->tabw); without, the text as
 * it is, line ends and last newline as the file has them. */
void render_src_print(SBuf *o, const struct Editor *e, struct Doc *d, int styled);

/* What a click at column x of the status bar of w is on: STATUS_ENC, STATUS_UPDATE, 0. */
enum { STATUS_ENC = 1, STATUS_UPDATE = 2 };
int render_status_at(const struct Win *w, int x);
/* The key a click at (x, y) on the message row's buttons stands for. Returns 0 if none. */
int render_hint_key(int x, int y, Key *k);
/* The button at (x, y) is held down (drawn in reverse) when on, none when off. */
void render_hint_press(int x, int y, int on);

#endif
