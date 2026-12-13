#include "render.h"
#include "keymap.h"
#include "md.h"
#include "menu.h"
#include "commands.h"
#include "i18n.h"
#include "doc.h"
#include "edit.h"
#include "editor.h"
#include "fold.h"
#include "git.h"
#include "hex.h"
#include "image.h"
#include "gfx.h"
#include "term.h"
#include "theme.h"
#include "themeedit.h"
#include "utf8.h"
#include "version.h"
#include "util.h"
#include "wrap.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* An image drawn with a graphics protocol: where, and all it depends on. Compared with memcmp
 * from d (the slot is zeroed first); id is kitty's image. */
#define GFX_SLOTS 8
typedef struct {
    int id;
    const Doc *d;
    const Win *w;
    const View *v;
    const unsigned char *px;
    long num, den, ox, oy;
    int x, y, cols, rows, cx0, cy0, cw, ch, proto, checker, has_bg;
    Rgb bg;
} GfxSlot;

struct Render {
    char **prev;
    size_t *prevlen;
    int nrows;
    int ncols;
    int cur_r, cur_c;
    int need_clear;
    const Theme *cur_theme;     /* the theme the cursor colour was set for, and its colour */
    Rgb cur_fg;
    int cur_depth;
    int cur_shape;              /* 0: the terminal's own cursor, 1: underlined (overwrite mode) */
    int cur_hidden;             /* no cursor: an image in the active pane */
    GfxSlot gs[GFX_SLOTS];      /* the images drawn with a graphics protocol, as they are */
    int ngs;
    SBuf frame, row;
};

Render *render_create(void)
{
    Render *r = xmalloc(sizeof *r);

    memset(r, 0, sizeof *r);
    r->need_clear = 1;
    return r;
}

static void drop_rows(Render *r)
{
    int i;

    for (i = 0; i < r->nrows; i++)
        free(r->prev[i]);
    free(r->prev);
    free(r->prevlen);
    r->prev = NULL;
    r->prevlen = NULL;
    r->nrows = 0;
}

void render_free(Render *r)
{
    drop_rows(r);
    sbuf_free(&r->frame);
    sbuf_free(&r->row);
    free(r);
}

void render_invalidate(Render *r)
{
    drop_rows(r);
    r->need_clear = 1;
    r->cur_r = r->cur_c = 0;
}

static void emit_cp(SBuf *o, uint32_t cp)
{
    char b[4];
    int n = utf8_encode(cp, b);

    sbuf_add(o, b, (size_t)n);
}

static void spaces(SBuf *o, size_t n)
{
    while (n-- > 0)
        sbuf_add(o, " ", 1);
}

/* Appends s limited to maxcols cells, replacing control characters with
 * '?' so that file names and messages cannot inject escape sequences.
 * Returns the cells used. */
static size_t fit_cols(SBuf *o, const char *s, size_t len, size_t maxcols)
{
    size_t i = 0, used = 0;

    while (i < len) {
        uint32_t cp;
        int n = utf8_decode(s + i, len - i, &cp);
        int w;

        if (cp < 0x20 || (cp >= 0x7F && cp < 0xA0))
            cp = '?';
        w = cp_width(cp);
        if (used + (size_t)w > maxcols)
            break;
        emit_cp(o, cp);
        used += (size_t)w;
        i += (size_t)n;
    }
    return used;
}

/* Like fit_cols, but when s does not fit it keeps the end, after a "…":
 * in a path the file name matters more than the leading directories. */
static size_t fit_tail(SBuf *o, const char *s, size_t len, size_t maxcols)
{
    size_t i = 0, start = 0, width = 0;

    while (i < len) {
        uint32_t cp;

        i += (size_t)utf8_decode(s + i, len - i, &cp);
        width += (size_t)((cp < 0x20 || (cp >= 0x7F && cp < 0xA0)) ? 1 : cp_width(cp));
    }
    if (width <= maxcols || maxcols == 0)
        return fit_cols(o, s, len, maxcols);

    while (width > maxcols - 1 && start < len) {
        uint32_t cp;

        start += (size_t)utf8_decode(s + start, len - start, &cp);
        width -= (size_t)((cp < 0x20 || (cp >= 0x7F && cp < 0xA0)) ? 1 : cp_width(cp));
    }
    emit_cp(o, 0x2026);
    return 1 + fit_cols(o, s + start, len - start, maxcols - 1);
}

static size_t name_cols(const char *s, size_t len)
{
    size_t i = 0, w = 0;

    while (i < len) {
        uint32_t cp;

        i += (size_t)utf8_decode(s + i, len - i, &cp);
        w += (size_t)((cp < 0x20 || (cp >= 0x7F && cp < 0xA0)) ? 1 : cp_width(cp));
    }
    return w;
}

/* Like fit_cols, but when s does not fit it keeps its start and its end, with a "…" (or "~")
 * between: in a file name the end has the extension. */
static size_t fit_mid(SBuf *o, const char *s, size_t len, size_t maxcols, int ascii)
{
    size_t width = name_cols(s, len), head, tail, start = 0;
    const char *dot = strrchr(s, '.');

    if (width <= maxcols || maxcols < 3)
        return fit_cols(o, s, len, maxcols);
    tail = (maxcols - 1) / 2;
    if (dot && dot > s) {
        size_t ext = name_cols(dot, len - (size_t)(dot - s));

        if (ext > tail && ext + 2 <= maxcols)
            tail = ext;             /* the whole extension, if a letter of the start stays */
    }
    head = fit_cols(o, s, len, maxcols - 1 - tail);
    sbuf_adds(o, ascii ? "~" : "\xe2\x80\xa6");
    while (width > tail && start < len) {
        uint32_t cp;

        start += (size_t)utf8_decode(s + start, len - start, &cp);
        width -= (size_t)((cp < 0x20 || (cp >= 0x7F && cp < 0xA0)) ? 1 : cp_width(cp));
    }
    return head + 1 + fit_cols(o, s + start, len - start, maxcols - 1 - head);
}

/* The chrome (bars, lists) in the theme's own colours, so that it does not depend on the
 * terminal's defaults: reverse video on a terminal whose colours do not match the theme gives
 * bars that vanish into the text area. Without a theme background it stays reverse video. */
static int themed(const Editor *e)
{
    return e->color_depth != COLOR_NONE && e->theme->has_bg;
}

static Rgb mix_rgb(Rgb a, Rgb b, int pct)
{
    Rgb r;

    r.r = (unsigned char)((a.r * pct + b.r * (100 - pct)) / 100);
    r.g = (unsigned char)((a.g * pct + b.g * (100 - pct)) / 100);
    r.b = (unsigned char)((a.b * pct + b.b * (100 - pct)) / 100);
    return r;
}

enum { BAR_ON, BAR_DIM, BAR_LIFT };

/* A bar: the text colour as background with the background colour as text (the look of reverse
 * video), dimmer for an inactive one, and BAR_LIFT for the active tab: the text area's colours. */
static void bar_rgb(SBuf *o, const Editor *e, int mode)
{
    const Theme *t = e->theme;

    sbuf_adds(o, "\x1b[22m");
    if (mode == BAR_LIFT) {
        theme_bg(o, e->color_depth, t->bg);
        theme_fg(o, e->color_depth, t->fg);
        sbuf_adds(o, "\x1b[1m");
    } else {
        theme_bg(o, e->color_depth, mode == BAR_ON ? t->fg : mix_rgb(t->fg, t->bg, 55));
        theme_fg(o, e->color_depth, t->bg);
    }
}

static void bar(SBuf *o, const Editor *e, int mode)
{
    if (!themed(e))
        sbuf_adds(o, mode == BAR_ON ? "\x1b[7m" : mode == BAR_DIM ? "\x1b[7;2m" : "\x1b[27;1m");
    else
        bar_rgb(o, e, mode);
}

/* Back to the text colour after a coloured word. */
static void fg_back(SBuf *o, const Editor *e)
{
    if (themed(e))
        theme_fg(o, e->color_depth, e->theme->fg);
    else
        sbuf_adds(o, "\x1b[39m");
}

/* The theme's text colour on bg, for what is not drawn as text, bar or list: else those cells
 * keep the terminal's own colours, a dark strip beside a light theme. Nothing without a theme
 * background. */
static void base_on(SBuf *o, const Editor *e, Rgb bg)
{
    if (themed(e)) {
        theme_bg(o, e->color_depth, bg);
        theme_fg(o, e->color_depth, e->theme->fg);
    }
}

static void base_off(SBuf *o, const Editor *e)
{
    if (themed(e))
        sbuf_adds(o, "\x1b[0m");
}

/* The vertical line between the browser and the panes, and between two panes. */
static void separator(SBuf *o, const Editor *e)
{
    base_on(o, e, e->theme->bg);
    sbuf_adds(o, e->glyphs == GLYPHS_ASCII ? "\x1b[2m|\x1b[22m" : "\x1b[2m\xe2\x94\x82\x1b[22m");
    base_off(o, e);
}

/* The background of a list row: the popup colours (the highlighted one for the chosen row);
 * without a theme background the chosen row is reverse video. */
static void row_on(SBuf *o, const Editor *e, int sel)
{
    if (themed(e)) {
        theme_bg(o, e->color_depth, sel ? e->theme->popup_sel : e->theme->popup);
        theme_fg(o, e->color_depth, e->theme->fg);
    } else if (sel) {
        sbuf_adds(o, "\x1b[7m");
    }
}

/* Turns reverse video on or off, only emitting it on a change. */
static void set_hl(SBuf *o, int *hl, int on)
{
    if (on == *hl)
        return;
    sbuf_adds(o, on ? "\x1b[7m" : "\x1b[27m");
    *hl = on;
}

/* Selects the foreground colour of a syntax class, only emitting it on a change. */
static void set_cls(SBuf *o, const Editor *e, int *cur, int cls)
{
    if (cls == *cur)
        return;
    theme_fg(o, e->color_depth, cls == SC_ADDED ? e->theme->git_add :
             cls == SC_REMOVED ? e->theme->git_del : e->theme->cls[cls]);
    *cur = cls;
}

/* The attributes of a Markdown preview's byte (MD_BOLD...), only emitting the changes; the code
 * blocks take the popup's background. */
static void set_md(SBuf *o, const Editor *e, int *at, int want)
{
    int ch = *at ^ want;

    if (!ch)
        return;
    if (ch & MD_BOLD)
        sbuf_adds(o, want & MD_BOLD ? "\x1b[1m" : "\x1b[22m");
    if (ch & MD_ITALIC)
        sbuf_adds(o, want & MD_ITALIC ? "\x1b[3m" : "\x1b[23m");
    if (ch & MD_UNDER)
        sbuf_adds(o, want & MD_UNDER ? "\x1b[4m" : "\x1b[24m");
    if ((ch & MD_CODEBG) && e->color_depth != COLOR_NONE) {
        if (want & MD_CODEBG)
            theme_bg(o, e->color_depth, e->theme->popup);
        else if (e->theme->has_bg)
            theme_bg(o, e->color_depth, e->theme->bg);
        else
            sbuf_adds(o, "\x1b[49m");
    }
    *at = want;
}

void render_md_print(SBuf *o, const Editor *e, const MdPreview *m, const Buffer *b, int styled)
{
    int colors = styled && e->color_depth != COLOR_NONE;
    size_t y, i;

    for (y = 0; y < b->nlines; y++) {
        const Line *l = &b->lines[y];
        const uint8_t *st = styled ? md_styles(m, y) : NULL;
        int cls = SC_NORMAL, at = 0;
        size_t end = l->len;

        /* the spaces that fill a code block out to the width are its background only */
        while (!colors && end > 0 && l->s[end - 1] == ' ')
            end--;
        for (i = 0; i < end; i++) {
            int want = st ? st[i] & ~MD_CLS : 0, c = st ? st[i] & MD_CLS : SC_NORMAL;
            int ch = at ^ want;

            if (colors && c != cls) {
                if (c == SC_NORMAL)
                    sbuf_adds(o, "\x1b[39m");
                else
                    theme_fg(o, e->color_depth, e->theme->cls[c]);
                cls = c;
            }
            if (ch & MD_BOLD)
                sbuf_adds(o, want & MD_BOLD ? "\x1b[1m" : "\x1b[22m");
            if (ch & MD_ITALIC)
                sbuf_adds(o, want & MD_ITALIC ? "\x1b[3m" : "\x1b[23m");
            if (ch & MD_UNDER)
                sbuf_adds(o, want & MD_UNDER ? "\x1b[4m" : "\x1b[24m");
            if ((ch & MD_CODEBG) && colors) {
                if (want & MD_CODEBG)
                    theme_bg(o, e->color_depth, e->theme->popup);
                else
                    sbuf_adds(o, "\x1b[49m");
            }
            at = want;
            sbuf_add(o, l->s + i, 1);
        }
        if (cls != SC_NORMAL || at)
            sbuf_adds(o, "\x1b[0m");
        sbuf_adds(o, "\n");
    }
}

void render_src_print(SBuf *o, const Editor *e, Doc *d, int styled)
{
    const Buffer *b = &d->buf;
    int colors = styled && e->color_depth != COLOR_NONE && d->syn;
    size_t y, i;

    if (!styled) {
        for (y = 0; y < b->nlines; y++) {
            sbuf_add(o, b->lines[y].s, b->lines[y].len);
            if (y + 1 < b->nlines || (b->final_newline && !(b->empty_origin && b->nlines == 1 &&
                                                            b->lines[0].len == 0)))
                sbuf_adds(o, b->crlf ? "\r\n" : "\n");
        }
        return;
    }
    if (colors && b->nlines > 0)
        syn_update(d->syn, &d->buf, b->nlines - 1);
    for (y = 0; y < b->nlines; y++) {
        const Line *l = &b->lines[y];
        const uint8_t *cls = colors ? syn_classes(d->syn, b, y) : NULL;
        int cur = SC_NORMAL;
        size_t col = 0;

        for (i = 0; i < l->len; ) {
            uint32_t cp;
            int n = utf8_decode(l->s + i, l->len - i, &cp);
            int c = cls ? cls[i] : SC_NORMAL;

            if (c != cur && cp != ' ' && cp != '\t') {
                if (c == SC_NORMAL)
                    sbuf_adds(o, "\x1b[39m");
                else
                    set_cls(o, e, &cur, c);
                cur = c;
            }
            if (cp == '\t') {
                size_t w = (size_t)char_cols(cp, col, d->tabw);

                spaces(o, w);
                col += w;
            } else {
                sbuf_add(o, l->s + i, (size_t)n);
                col += (size_t)char_cols(cp, col, d->tabw);
            }
            i += (size_t)n;
        }
        if (cur != SC_NORMAL)
            sbuf_adds(o, "\x1b[39m");
        sbuf_adds(o, "\n");
    }
}

/* Bold + underline marks a bracket and its partner, without needing colours. */
static void set_br(SBuf *o, int *br, int on)
{
    if (on == *br)
        return;
    sbuf_adds(o, on ? "\x1b[1;4m" : "\x1b[22;24m");
    *br = on;
}

/* Search matches: the theme's background, or an underline without colours. */
static void set_mt(SBuf *o, const Editor *e, int *mt, int on)
{
    if (on == *mt)
        return;
    if (e->color_depth != COLOR_NONE) {
        if (on)
            theme_bg(o, e->color_depth, e->theme->match);
        else if (e->theme->has_bg)
            theme_bg(o, e->color_depth, e->theme->bg);
        else
            sbuf_adds(o, "\x1b[49m");
    } else {
        sbuf_adds(o, on ? "\x1b[4m" : "\x1b[24m");
    }
    *mt = on;
}

/* The suggestion popup as seen from one pane row: a "hole" in the line where
 * the popup's cells go instead of the text. */
typedef struct {
    int on;
    int row0, h;            /* screen rows of the popup */
    int cx, w;              /* first column inside the pane, width in cells */
} PopupGeom;

typedef struct {
    size_t c0, c1;          /* line columns [c0, c1) covered */
    const Cand *cand;
    int sel;
} Ovl;

/* Appends one popup row, exactly w cells wide, in its own colours. */
static void emit_popup(SBuf *o, const Editor *e, const Ovl *ov)
{
    size_t w = ov->c1 - ov->c0, used = 0;
    const char *name = ov->cand->sig ? ov->cand->sig : ov->cand->text;

    if (e->color_depth != COLOR_NONE) {
        sbuf_adds(o, "\x1b[0m");
        theme_fg(o, e->color_depth, e->theme->fg);
        theme_bg(o, e->color_depth, ov->sel ? e->theme->popup_sel : e->theme->popup);
    } else {
        sbuf_adds(o, ov->sel ? "\x1b[0;1m" : "\x1b[0;7m");
    }
    sbuf_adds(o, ov->sel ? ">" : " ");
    used = 1;
    used += fit_cols(o, name, strlen(name), w > used ? w - used : 0);
    if (ov->cand->kind == CAND_SNIPPET && w > used + 9) {
        spaces(o, w - used - 7 - 1);
        sbuf_adds(o, "snippet");
        used = w - 1;
    } else if (ov->cand->kind >= CAND_FUNC && w > used + 3) {
        static const char tag[] = { 'f', 'c', 'm', 'p', 'k', 'v' };

        spaces(o, w - used - 2);
        sbuf_adds(o, "\x1b[2m");
        sbuf_add(o, &tag[ov->cand->kind - CAND_FUNC], 1);
        sbuf_adds(o, "\x1b[22m");
        used = w - 1;
    }
    spaces(o, w > used ? w - used : 0);
    sbuf_adds(o, "\x1b[0m");
}

static void popup_geom(const Editor *e, PopupGeom *g)
{
    const Win *aw = e->layout.active;
    const Complete *c = &e->comp;
    const Line *l;
    size_t i, wmax = 0, h;
    int r, w, cx;

    memset(g, 0, sizeof *g);
    if (!c->on || c->n == 0 || e->picker.on || e->prompt_on || c->y >= e->buf->nlines)
        return;
    l = &e->buf->lines[c->y];
    h = c->n - c->top < COMPLETE_ROWS ? c->n - c->top : COMPLETE_ROWS;
    /* the width of the whole list, so that the popup does not jump while scrolling */
    for (i = 0; i < c->n; i++) {
        const char *t = c->v[i].sig ? c->v[i].sig : c->v[i].text;
        size_t n = utf8_cols(t, strlen(t), strlen(t), 8);

        if (c->v[i].kind == CAND_SNIPPET)
            n += 9;
        else if (c->v[i].kind >= CAND_FUNC)
            n += 3;
        if (n > wmax)
            wmax = n;
    }
    w = (int)wmax + 2;
    if (w > 100)
        w = 100;
    if (w < 8)
        w = 8;
    if (w > win_text_w(aw))
        w = win_text_w(aw);
    {
        size_t row = 0, col = 0;

        editor_screen_at(aw, &aw->view, c->y, c->x < l->len ? c->x : l->len, &row, &col);
        r = aw->y + (int)row;
        cx = (int)col;
    }
    {
        /* as many rows as fit under the cursor line, or above it; at least one */
        int below = aw->y + aw->h - 2 - r, above = r - aw->y, room = below >= above ? below : above;
        size_t take = h;

        if (room < 1)
            return;
        if (take > (size_t)room) {
            h = (size_t)room;
            take = h;
            ((Complete *)c)->rows = h;  /* so the selection scrolls within what is shown */
        } else {
            ((Complete *)c)->rows = 0;
        }
        if ((int)take <= below)
            g->row0 = r + 1;
        else
            g->row0 = r - (int)take;
        h = take;
    }
    if (cx < 0)
        cx = 0;
    if (cx + w > win_text_w(aw))
        cx = win_text_w(aw) - w;
    g->on = 1;
    g->h = (int)h;
    g->cx = cx;
    g->w = w;
}

/* The Git margin cell: a coloured mark, or a blank. */
static void emit_gutter(SBuf *o, const Editor *e, int mark, int colors)
{
    Rgb c;

    if (mark == GIT_NONE || mark > GIT_DEL) {
        sbuf_adds(o, " ");
        return;
    }
    if (e->color_depth != COLOR_NONE) {
        c = mark == GIT_ADD ? e->theme->git_add : mark == GIT_MOD ? e->theme->git_mod
                                                                    : e->theme->git_del;
        theme_fg(o, e->color_depth, c);
    }
    sbuf_adds(o, mark == GIT_ADD ? "+" : mark == GIT_MOD ? "~" : "_");
    if (e->color_depth != COLOR_NONE) {
        if (colors)
            theme_fg(o, e->color_depth, e->theme->fg);
        else
            sbuf_adds(o, "\x1b[39m");
    }
}

/* The marks of the invisible characters (show_invisibles), in the glyphs chosen: a tab, a
 * trailing space, a line end LF, a line end CR LF. */
enum { INV_TAB, INV_SPACE, INV_LF, INV_CRLF };

static void emit_invisible(SBuf *o, const Editor *e, int which)
{
    static const char *const uni[] = { "\xe2\x86\x92", "\xc2\xb7", "\xe2\x86\xb5", "\xc2\xb6" };
    static const char *const win[] = { "\xe2\x86\x92", "\xc2\xb7", "\xc2\xac", "\xc2\xb6" };
    static const char *const asc[] = { ">", ".", "$", "<" };

    sbuf_adds(o, "\x1b[2m");
    sbuf_adds(o, (e->glyphs == GLYPHS_ASCII ? asc : e->glyphs == GLYPHS_WINDOWS ? win : uni)[which]);
    sbuf_adds(o, "\x1b[22m");
}

/* The number of line y in the column of the line numbers, numw cells: the cursor's line plain,
 * the others dim. */
static void emit_number(SBuf *o, size_t y, int numw, int current)
{
    char dg[24];
    size_t n = y + 1;
    int k = 0;

    do
        dg[k++] = (char)('0' + n % 10);
    while ((n /= 10) > 0 && k < 24);
    if (!current)
        sbuf_adds(o, "\x1b[2m");
    if (numw - 1 > k)
        spaces(o, (size_t)(numw - 1 - k));
    while (k > 0)
        sbuf_add(o, &dg[--k], 1);
    sbuf_add(o, " ", 1);
    if (!current)
        sbuf_adds(o, "\x1b[22m");
}

/* One line of a pane's text, exactly w->w cells wide (the margin included). */
/* The start screen's line for row r of a window of h text rows, "" for none: the name and the
 * version, what it is, the credits and the keys to begin with, centred above the middle. */
static int intro_line(const Editor *e, int r, int h, char *out, size_t n)
{
    static const struct { const char *id, *what; } k[] = {
        { "help", N_("help") }, { "palette", N_("commands") }, { "open", N_("open") },
        { "quick_open", N_("find a file") },
    };
    int top = (h - 7) / 2, i = r - top;

    out[0] = '\0';
    if (h < 9 || i < 0 || i > 6)
        return 0;
    if (i == 0)
        snprintf(out, n, "xted %s", XTED_VERSION);
    else if (i == 1)
        snprintf(out, n, "%s", tr("a text editor for the terminal"));
    else if (i == 3)
        snprintf(out, n, tr("Copyright (C) %s %s, %s license"), XTED_YEAR, XTED_AUTHOR, XTED_LICENSE);
    else if (i == 4)
        snprintf(out, n, "%s", XTED_SITE);
    else if (i == 6) {
        size_t j, len = 0;

        for (j = 0; j < sizeof k / sizeof k[0]; j++) {
            char key[64];
            int cmd = command_by_id(k[j].id);

            if (cmd < 0)
                continue;
            keymap_label(&e->km, cmd, key, sizeof key);
            if (!key[0])
                continue;
            key[strcspn(key, ",")] = '\0';
            len += (size_t)snprintf(out + len, n - len, "%s%s %s", len ? "   " : "", key, tr(k[j].what));
            if (len >= n)
                break;
        }
    }
    return i == 0 ? 2 : 1;
}

/* g: the row of a wrapped line to draw (NULL: the line from coloff on). */
static void text_row(SBuf *o, const Editor *e, const Win *w, size_t y, int active,
                     const Ovl *ov, const WrapSeg *g)
{
    const Doc *d = w->doc;
    const View *v = &w->view;
    const Line *l;
    const uint8_t *cls;
    size_t tw = (size_t)win_text_w(w), left = g ? g->c0 : v->coloff;
    size_t right = left + (g ? tw - (g->indent < tw ? g->indent : tw - 1) : tw);
    size_t lim, base = g ? g->c0 - g->indent : v->coloff;
    int gut = win_gutter(w);
    size_t i = 0, col = 0, sel_from = 0, sel_to = 0;
    int colors, cur = SC_NORMAL, br = 0, prev_visible = 0, hl = 0, sel_nl = 0, has_sel;
    Matcher *hm = e->find.hl && e->find.m && e->find.m->valid ? e->find.m : NULL;
    size_t mr[32][2], nm = 0, mk = 0;
    int mt = 0, ov_done = 0, xeol = 0, at = 0, eol;
    size_t trail = 0;
    const uint8_t *mds = NULL;
    size_t xr[64][2], nxr = 0, xi;
    int bg_row = e->color_depth != COLOR_NONE && e->theme->has_bg;

    if (y >= d->buf.nlines) {
        if (bg_row)
            theme_bg(o, e->color_depth, e->theme->bg);
        spaces(o, (size_t)gut);
        if (ov) {
            size_t pc = ov->c0 - base;

            if (pc >= 1) {
                sbuf_adds(o, "\x1b[2m~\x1b[22m");
                spaces(o, pc - 1);
            }
            emit_popup(o, e, ov);
            if (bg_row)
                theme_bg(o, e->color_depth, e->theme->bg);
            spaces(o, tw - (ov->c1 - base));
        } else {
            char t[200];
            int kind = 0;
            size_t lw;

            /* the start screen, in the empty document xted opens with nothing to show */
            if (e->intro && d == e->doc && !d->buf.path && d->buf.nlines == 1 && d->buf.lines[0].len == 0)
                kind = intro_line(e, (int)(y - v->rowoff), w->h - 1, t, sizeof t);
            lw = kind ? utf8_cols(t, strlen(t), strlen(t), 8) : 0;
            sbuf_adds(o, "\x1b[2m~\x1b[22m");
            if (kind && lw > 0 && lw + 2 < tw) {
                size_t pad = (tw - lw) / 2;

                spaces(o, pad - 1);
                sbuf_adds(o, kind == 2 ? "\x1b[1m" : "\x1b[2m");
                sbuf_adds(o, t);
                sbuf_adds(o, kind == 2 ? "\x1b[22m" : "\x1b[22m");
                spaces(o, tw - pad - lw);
            } else {
                spaces(o, tw - 1);
            }
        }
        if (bg_row)
            sbuf_adds(o, "\x1b[0m");
        return;
    }
    l = &d->buf.lines[y];
    colors = e->color_depth != COLOR_NONE && (d->syn || e->theme->has_bg || d->md);
    mds = d->md ? md_styles(d->md, y) : NULL;
    if (colors) {
        theme_fg(o, e->color_depth, e->theme->fg);
        if (e->theme->has_bg)
            theme_bg(o, e->color_depth, e->theme->bg);
    }
    if (win_numw(w) && g && g->k > 0)
        spaces(o, (size_t)win_numw(w));     /* the rows after the first have no number */
    else if (win_numw(w))
        emit_number(o, y, win_numw(w), active && y == v->cy);
    if (d->gutter)
        emit_gutter(o, e, g && g->k > 0 ? GIT_NONE : l->git, colors);
    lim = g ? g->to : l->len;
    cls = colors ? syn_classes(d->syn, &d->buf, y) : NULL;
    has_sel = active && edit_view_sel_line(&d->buf, v, y, &sel_from, &sel_to, &sel_nl);
    if (hm)
        nm = sm_line_matches(hm, l->s, l->len, mr, 32);
    /* the other cursors of multi-cursor mode: their selections and a cell at each cursor */
    if (active)
        for (xi = 0; xi < e->nxc && nxr < 64; xi++) {
            const Cursor *c = &e->xc[xi];
            View cv;
            size_t f, t;
            int nl;

            cv.cy = c->cy;
            cv.cx = c->cx;
            cv.sel_on = c->sel_on;
            cv.ay = c->ay;
            cv.ax = c->ax;
            if (edit_view_sel_line(&d->buf, &cv, y, &f, &t, &nl)) {
                xr[nxr][0] = f;
                xr[nxr][1] = t;
                nxr++;
                if (nl)
                    xeol = 1;
            }
            if (c->cy == y && nxr < 64) {
                if (c->cx < l->len) {
                    xr[nxr][0] = c->cx;
                    xr[nxr][1] = utf8_next(l->s, l->len, c->cx);
                    nxr++;
                } else {
                    xeol = 1;
                }
            }
        }

    /* the trailing blanks, drawn as dots with show_invisibles */
    if (d->invisibles) {
        trail = l->len;
        while (trail > 0 && (l->s[trail - 1] == ' ' || l->s[trail - 1] == '\t'))
            trail--;
    }
    if (g && g->indent > 0) {
        /* the indent of a wrapped row; a popup may start inside it */
        if (ov && ov->c0 < left) {
            spaces(o, ov->c0 - base);
            emit_popup(o, e, ov);
            if (colors) {
                theme_fg(o, e->color_depth, e->theme->fg);
                if (e->theme->has_bg)
                    theme_bg(o, e->color_depth, e->theme->bg);
            }
            ov_done = 1;
            if (ov->c1 < left)
                spaces(o, left - ov->c1);
        } else {
            spaces(o, g->indent < tw ? g->indent : tw - 1);
        }
    }
    if (g) {
        i = g->from;                /* the columns of tabs count from the start of the line */
        col = g->c0;
    }
    while (i < lim && col < right) {
        uint32_t cp;
        int n = utf8_decode(l->s + i, l->len - i, &cp);
        size_t cw = (size_t)char_cols(cp, col, d->tabw);
        size_t start = col, stop = col + cw;
        int selected = has_sel && i >= sel_from && i < sel_to;
        size_t xk;

        int mark = active && e->match_on &&
                   ((y == e->by && i == e->bx) || (y == e->my && i == e->mx));
        int cc = mds ? (mds[i] & MD_CLS) : cls ? cls[i] : SC_NORMAL;
        int inm;

        for (xk = 0; xk < nxr; xk++)
            if (i >= xr[xk][0] && i < xr[xk][1])
                selected = 1;

        while (mk < nm && mr[mk][1] <= i)
            mk++;
        inm = mk < nm && i >= mr[mk][0];
        i += (size_t)n;
        if (cw == 0) {
            /* a combining mark belongs to the character before it */
            if (prev_visible)
                emit_cp(o, cp);
            continue;
        }
        if (ov && (ov_done || stop > ov->c0)) {
            /* the popup replaces the columns [c0, c1) of the line */
            if (!ov_done) {
                if (start < ov->c0 && start >= left)
                    spaces(o, ov->c0 - start);
                set_hl(o, &hl, 0);
                set_mt(o, e, &mt, 0);
                set_br(o, &br, 0);
                emit_popup(o, e, ov);
                if (colors) {
                    theme_fg(o, e->color_depth, e->theme->fg);
                    if (e->theme->has_bg)
                        theme_bg(o, e->color_depth, e->theme->bg);
                }
                cur = SC_NORMAL;
                ov_done = 1;
            }
            if (start < ov->c1) {
                col = stop;             /* under the popup, which fills up to c1 */
                if (stop > ov->c1)      /* a tab or wide character cut by the popup's edge */
                    spaces(o, (stop < right ? stop : right) - ov->c1);
                continue;
            }
        }
        col = stop;
        if (stop <= left) {
            prev_visible = 0;
            continue;
        }
        set_hl(o, &hl, selected);
        set_mt(o, e, &mt, inm && !selected);
        set_br(o, &br, mark);
        if (colors)
            set_cls(o, e, &cur, cc);
        if (mds)
            set_md(o, e, &at, mds[i - (size_t)n] & ~MD_CLS);
        if (start >= left && stop <= right) {
            if (cp == '\t' && d->invisibles) {
                emit_invisible(o, e, INV_TAB);
                spaces(o, cw - 1);
            } else if (cp == '\t') {
                spaces(o, cw);
            } else if (cp == ' ' && d->invisibles && i - (size_t)n >= trail) {
                emit_invisible(o, e, INV_SPACE);
            } else if (cw == 2 && (cp < 0x20 || (cp >= 0x7F && cp < 0xA0))) {
                /* ^X is drawn in reverse video; inside a selection that is already on */
                sbuf_adds(o, hl ? "^" : "\x1b[7m^");
                emit_cp(o, cp < 0x20 ? cp + 64 : '?');
                if (!hl)
                    sbuf_adds(o, "\x1b[27m");
            } else {
                emit_cp(o, cp);
            }
            prev_visible = 1;
        } else {
            /* wide character or tab cut by the window edge */
            size_t vs = start > left ? start : left;
            size_t vt = stop < right ? stop : right;

            spaces(o, vt - vs);
            prev_visible = 0;
        }
    }
    set_hl(o, &hl, 0);
    set_mt(o, e, &mt, 0);
    set_br(o, &br, 0);
    set_md(o, e, &at, 0);
    if (ov && ov_done && col < ov->c1)
        col = ov->c1;               /* the popup was drawn before the text of the row */
    if (ov && !ov_done) {
        /* the line ends before the popup */
        if (col < ov->c0)
            spaces(o, ov->c0 - (col > left ? col : left));
        emit_popup(o, e, ov);
        if (colors) {
            theme_fg(o, e->color_depth, e->theme->fg);
            if (e->theme->has_bg)
                theme_bg(o, e->color_depth, e->theme->bg);
        }
        col = ov->c1;
        ov_done = 1;
    }
    /* a selection running past the end of the line shows the newline as one cell; with
     * show_invisibles the line end has its mark (none on a last line with no newline) */
    eol = d->invisibles && !ov && (y + 1 < d->buf.nlines || d->buf.final_newline);
    if (g && !g->last) {
        eol = 0;                    /* the line goes on in the next row */
        sel_nl = xeol = 0;
    }
    if (((has_sel && sel_nl) || xeol) && !ov && col >= left && col < right) {
        sbuf_adds(o, "\x1b[7m");
        if (eol)
            emit_invisible(o, e, d->buf.crlf ? INV_CRLF : INV_LF);
        else
            sbuf_adds(o, " ");
        sbuf_adds(o, "\x1b[27m");
        col++;
    } else if (eol && col >= left && col < right) {
        emit_invisible(o, e, d->buf.crlf ? INV_CRLF : INV_LF);
        col++;
    }
    if (col < left)
        col = left;
    if (l->fold > 0 && !ov && (!g || g->last) && col + 2 < right) {
        char lab[40];
        size_t hid = l->fold;

        if (y + 1 + hid > d->buf.nlines)
            hid = d->buf.nlines - 1 - y;
        snprintf(lab, sizeof lab, tr(" \xe2\x8b\xaf %zu lines"), hid);
        sbuf_adds(o, "\x1b[2m");
        col += fit_cols(o, lab, strlen(lab), right - col);
        sbuf_adds(o, "\x1b[22m");
    }
    if (col < right)
        spaces(o, right - col);
    if (colors)
        sbuf_adds(o, "\x1b[0m");
}

/* Display name of the tab of document i: the file name, with its folder when
 * two open files share it, after the digit of Alt+1..Alt+8 (Alt+9: the last tab). */
static void tab_label(const Editor *e, size_t i, char *out, size_t outsz)
{
    const Doc *d = e->docs[i];
    const char *base = doc_base_name(d), *p = d->buf.path;
    size_t k;
    int dup = 0;
    char num[4] = "";

    if (i < 8)
        snprintf(num, sizeof num, "%d ", (int)i + 1);
    else if (i == e->ndocs - 1)
        snprintf(num, sizeof num, "9 ");

    for (k = 0; k < e->ndocs; k++)
        if (k != i && strcmp(doc_base_name(e->docs[k]), base) == 0)
            dup = 1;
    if (dup && p) {
        const char *slash = base - 1;

        if (slash > p) {
            const char *prev = slash - 1;

            while (prev > p && prev[-1] != '/')
                prev--;
            base = prev;
        }
    }
    snprintf(out, outsz, "%s%s%s", num, base, d->buf.modified ? "*" : "");
}

/* Width of every tab (wd, one entry per document) and the first one shown: the bar scrolls so
 * that the active tab is the last one that has to fit. */
static size_t tab_widths(const Editor *e, size_t *wd)
{
    size_t cols = (size_t)e->cols, i, start = 0, act = 0;
    char label[300];

    for (i = 0; i < e->ndocs; i++) {
        size_t n;

        tab_label(e, i, label, sizeof label);
        n = utf8_cols(label, strlen(label), strlen(label), 8);
        wd[i] = (n > 24 ? 24 : n) + 2;
        if (e->docs[i] == e->doc)
            act = i;
    }
    for (;;) {
        size_t sum = 0;

        for (i = start; i <= act; i++)
            sum += wd[i];
        if (sum <= cols || start >= act)
            break;
        start++;
    }
    return start;
}

size_t render_tab_at(const Editor *e, int x)
{
    size_t *wd, i, start, pos = 0, found = (size_t)-1;

    if (e->ndocs == 0 || x < 0 || x >= e->cols)
        return found;
    wd = xmalloc(e->ndocs * sizeof *wd);
    start = tab_widths(e, wd);
    for (i = start; i < e->ndocs && pos < (size_t)e->cols; i++) {
        if ((size_t)x < pos + wd[i]) {
            found = i;
            break;
        }
        pos += wd[i];
    }
    free(wd);
    return found;
}

static void tab_row(SBuf *o, const Editor *e)
{
    size_t cols = (size_t)e->cols, used = 0, i, start;
    size_t *wd = xmalloc(e->ndocs * sizeof *wd);
    char label[300];

    start = tab_widths(e, wd);
    bar(o, e, BAR_ON);
    for (i = start; i < e->ndocs && used < cols; i++) {
        int on = e->docs[i] == e->doc;

        tab_label(e, i, label, sizeof label);
        if (on)
            bar(o, e, BAR_LIFT);
        else
            bar(o, e, BAR_ON);
        used += 1;
        sbuf_adds(o, " ");
        used += fit_cols(o, label, strlen(label), wd[i] - 2 < cols - used ? wd[i] - 2 : cols - used);
        if (used < cols) {
            sbuf_adds(o, " ");
            used++;
        }
    }
    bar(o, e, BAR_ON);
    spaces(o, cols - used);
    sbuf_adds(o, "\x1b[0m");
    free(wd);
}

/* Where each status bar shows the encoding and the new version, for a click on them
 * (render_status_at) */
#define ENC_HITS 64
static struct { const Win *w; int x0, x1, what; } enc_hits[ENC_HITS];
static size_t nenc;

int render_status_at(const Win *w, int x)
{
    size_t i;

    for (i = 0; i < nenc; i++)
        if (enc_hits[i].w == w && x >= enc_hits[i].x0 && x < enc_hits[i].x1)
            return enc_hits[i].what;
    return 0;
}

static void badge_on(SBuf *o, const Editor *e, Rgb back);

static void status_row(SBuf *o, const Win *w, int active, int scan, const Editor *e)
{
    /* the image the file browser is on, in place of the active pane's document */
    const Doc *d = active && e->peek ? e->peek : w->doc;
    SBuf right = SBUF_INIT;
    const char *name = d->title ? d->title : d->buf.path ? d->buf.path : tr("[Untitled]");
    char mark[16];
    size_t cols = (size_t)w->w, lmax, used = 0, marklen;
    int hint_on, short_right = 0;
    char scope_txt[160] = "";
    size_t scope_w = 0, name_w = 0, enc0 = 0, enc1 = 0, updw = 0;
    char upd[48] = "";

    snprintf(mark, sizeof mark, "%s%s", d->buf.modified ? " [+]" : "",
             d->readonly && !d->scratch && !d->img ? " [RO]" : "");
    marklen = strlen(mark);
    if (scan >= 0 && cols >= 48)
        sbuf_addf(&right, tr(" Scanning %c "), "|/-\\"[scan & 3]);
    else if (scan >= 0)
        sbuf_addf(&right, " %c ", "|/-\\"[scan & 3]);
    if (active && e->mrec_on)
        sbuf_adds(&right, " [REC] ");
    if (active && e->ai.on)
        sbuf_addf(&right, " AI%s%s… ", e->ai.model[0] && cols >= 60 ? " " : "",
                  cols >= 60 ? e->ai.model : "");
    hint_on = active && e->hint[0] && cols >= 48;
    if (!hint_on && active && e->scope[0] && cols >= 48) {
        /* the scope wins over the details at the right when both do not fit */
        snprintf(scope_txt, sizeof scope_txt, tr("in %s"), e->scope);
        scope_w = utf8_cols(scope_txt, strlen(scope_txt), strlen(scope_txt), 8);
        name_w = utf8_cols(name, strlen(name), strlen(name), 8);
        short_right = cols < 1 + marklen + (name_w < 16 ? name_w : 16) + 2 + scope_w + 1 + 62;
    }
    if (d->img) {
        char is[120];

        editor_img_status(w, d, active && e->peek ? &e->peek_view : &w->view, is, sizeof is);
        if (utf8_cols(is, strlen(is), strlen(is), 8) + 18 <= cols)
            sbuf_adds(&right, is);
    } else if (d->hex) {
        char hs[200];
        size_t nw = utf8_cols(name, strlen(name), strlen(name), 8), room;

        /* the name keeps up to 16 columns, the rest is for the values */
        nw = 2 + marklen + (nw < 16 ? nw : 16);
        room = cols > nw ? cols - nw : 0;
        editor_hex_status(e, d, &w->view, hs, sizeof hs, room);
        sbuf_adds(&right, hs);
    } else if (cols >= 48 && !hint_on && !short_right) {
        char style[24] = "";

        if (cols >= 62)
            snprintf(style, sizeof style, d->expand_tab ? tr("  Spaces %d") : "  Tab %d",
                     d->expand_tab ? d->indent_w : d->tabw);
        if (e->sel_mode && active)
            sbuf_addf(&right, " %s ", e->sel_mode == 2 ? tr("SEL LINES") : tr("SEL"));
        if (e->overwrite && active)
            sbuf_addf(&right, " %s ", tr("OVR"));
        sbuf_addf(&right, " %s  %s  ", syn_name(d->syn), d->buf.crlf ? "CRLF" : "LF");
        enc0 = right.len;
        sbuf_adds(&right, buf_enc_name(d->buf.enc));
        enc1 = right.len;
        sbuf_addf(&right, "%s  Ln %zu, Col %zu ", style, w->view.cy + 1,
                  editor_view_col(&d->buf, &w->view, d->tabw) + 1);
    }
    else if (cols >= 20)    /* also while a call is shown: the room goes to its signature */
        sbuf_addf(&right, " Ln %zu, Col %zu ", w->view.cy + 1,
                  editor_view_col(&d->buf, &w->view, d->tabw) + 1);

    /* a newer xted: on the active pane, while it leaves room for the name */
    if (active && e->upd.latest[0] && !e->viewer) {
        snprintf(upd, sizeof upd, " %s %s ", e->glyphs == GLYPHS_ASCII ? "^" : "\xe2\x86\x91",
                 e->upd.latest);
        updw = utf8_cols(upd, strlen(upd), strlen(upd), 8);
        if (right.len + updw + 24 > cols)
            updw = 0;
    }
    /* left part is " name [+]"; the modified mark wins over the name when space is tight */
    lmax = cols > right.len + updw ? cols - right.len - updw : cols;
    bar(o, e, active ? BAR_ON : BAR_DIM);
    if (lmax >= 1 + marklen) {
        size_t room = lmax - 1 - marklen, nmax = room;
        int hint = hint_on && room >= 30;
        int scope = !hint && scope_txt[0] && room >= 30;

        /* with a call or a scope to show, the name keeps a third of the room (at least 16
         * columns); the scope takes only what it needs */
        if ((hint || scope) && nmax > (room / 3 >= 16 ? room / 3 : 16))
            nmax = room / 3 >= 16 ? room / 3 : 16;
        if (scope)
            nmax = room > scope_w + 3 + nmax ? room - scope_w - 3 : nmax;
        sbuf_adds(o, " ");
        used = 1 + fit_tail(o, name, strlen(name), (hint || scope) ? nmax : room);
        sbuf_adds(o, mark);
        used += marklen;
        if (hint && lmax > used + 12) {
            size_t n = strlen(e->hint), a = e->hint_a, b = e->hint_b;

            if (b > n || a >= b)
                a = b = 0;
            spaces(o, 2);
            used += 2;
            used += fit_cols(o, e->hint, a ? a : n, lmax - used - 1);
            if (a < b) {
                size_t cap = lmax > used + 3 ? lmax - used - 3 : 0, m;

                if (cap > 0) {
                    sbuf_adds(o, "[\x1b[1m");
                    m = fit_cols(o, e->hint + a, b - a, cap);
                    sbuf_adds(o, "\x1b[22m]");
                    used += m + 2;
                    if (m == utf8_cols(e->hint + a, b - a, b - a, 8) && lmax > used)
                        used += fit_cols(o, e->hint + b, n - b, lmax - used - 1);
                }
            }
        } else if (scope && lmax > used + 12) {
            spaces(o, 2);
            used += 2;
            used += fit_cols(o, scope_txt, strlen(scope_txt), lmax - used - 1);
        }
    }
    spaces(o, lmax > used ? lmax - used : 0);
    if (updw && nenc < ENC_HITS) {
        badge_on(o, e, e->theme->cls[SC_KEYWORD]);
        sbuf_adds(o, upd);
        sbuf_adds(o, "\x1b[0m");
        bar(o, e, BAR_ON);
        enc_hits[nenc].w = w;
        enc_hits[nenc].what = STATUS_UPDATE;
        enc_hits[nenc].x0 = w->x + (int)lmax;
        enc_hits[nenc++].x1 = w->x + (int)(lmax + updw);
    }
    if (cols > right.len) {
        sbuf_add(o, right.p, right.len);
        if (enc1 > enc0 && !d->scratch && nenc < ENC_HITS) {
            enc_hits[nenc].w = w;
            enc_hits[nenc].what = STATUS_ENC;
            enc_hits[nenc].x0 = w->x + (int)(cols - right.len + enc0);
            enc_hits[nenc++].x1 = w->x + (int)(cols - right.len + enc1);
        }
    }
    sbuf_adds(o, "\x1b[0m");
    sbuf_free(&right);
}

/* Indentation and arrow of a row of the browser: one column a level, at most half of it. */
static size_t tree_lead(const TreeEntry *en, size_t w)
{
    size_t ind = (size_t)en->depth;

    if (ind > w / 2)
        ind = w / 2;
    return ind + 2 <= w ? ind + 2 : ind;
}

int render_tree_cut(const Editor *e, size_t i)
{
    size_t w = (size_t)e->sidebar_w;
    const TreeEntry *en;

    if (!e->tree_ready || i >= e->tree.n || w == 0)
        return 0;
    en = &e->tree.e[i];
    return name_cols(en->name, strlen(en->name)) > w - tree_lead(en, w);
}

static void sidebar_row(SBuf *o, const Editor *e, int y)
{
    size_t w = (size_t)e->sidebar_w, used = 0;
    size_t i = e->tree.top + (size_t)y;

    if (e->tree_ready && i < e->tree.n) {
        const TreeEntry *en = &e->tree.e[i];
        int sel = i == e->tree.sel;
        size_t ind = (size_t)en->depth;

        if (sel) {
            bar(o, e, e->sidebar_focus ? BAR_ON : BAR_DIM);
        } else {
            /* the browser is a panel of its own: the grey of the list rows */
            base_on(o, e, e->theme->popup);
            if (en->is_dir)
                sbuf_adds(o, "\x1b[1m");
        }
        if (ind > w / 2)
            ind = w / 2;
        spaces(o, ind);
        used = ind;
        if (used + 2 <= w) {
            /* unicode ▸ ▾; windows ► ▼, which every Windows console font has (WGL4); ascii + - */
            sbuf_adds(o, !en->is_dir ? "  " : e->glyphs == GLYPHS_ASCII ? (en->open ? "- " : "+ ")
                         : e->glyphs == GLYPHS_WINDOWS ? (en->open ? "\xe2\x96\xbc " : "\xe2\x96\xba ")
                                                       : (en->open ? "\xe2\x96\xbe " : "\xe2\x96\xb8 "));
            used += 2;
        }
        used += fit_mid(o, en->name, strlen(en->name), w - used, e->glyphs == GLYPHS_ASCII);
        spaces(o, w - used);
        sbuf_adds(o, "\x1b[0m");
        return;
    }
    base_on(o, e, e->theme->popup);
    spaces(o, w);
    base_off(o, e);
}

/* *pcol receives the cursor column (0-based) when a prompt is active. */
/* The keys that work in the search bar, shown at the right of its row: the options with the state
 * they are in (bold when on), then Invio and Esc. Longer wordings first; the first that fits is used. */
typedef struct {
    const char *txt;
    int on;                 /* 1: the option is on, 0: off, -1: not an option */
    uint32_t code;          /* the key a click on it sends */
    int mods;
} HintSeg;

#define HINT_MAXSEG 6

static size_t hint_cols(const HintSeg *g, size_t n)
{
    size_t i, w = 0;

    for (i = 0; i < n; i++)
        w += utf8_cols(g[i].txt, strlen(g[i].txt), strlen(g[i].txt), 8) + (i ? 2 : 0);
    return w;
}

/* Picks the longest wording that fits in room cells; returns its width (0: none fits) and the
 * segments in g and *n. */
static size_t find_hint(const Editor *e, size_t room, HintSeg *g, size_t *n)
{
    const Find *f = &e->find;
    int mode = f->mode, cs = f->cs, wd = f->word, rx = f->regex;
    const char *go = mode == FIND_FILES ? tr("Enter searches") : f->replace ? tr("Enter next")
                                                                       : tr("Enter closes");
    HintSeg t[3][HINT_MAXSEG];
    size_t nt[3], k, i;

    if (mode == FIND_WITH) {
        HintSeg a[] = { { tr("Enter starts"), -1, KEY_ENTER, 0 }, { tr("Esc cancels"), -1, KEY_ESC, 0 } };
        HintSeg b[] = { { tr("Enter"), -1, KEY_ENTER, 0 }, { "Esc", -1, KEY_ESC, 0 } };

        memcpy(t[0], a, sizeof a);
        nt[0] = 2;
        memcpy(t[1], b, sizeof b);
        nt[1] = nt[2] = 2;
        memcpy(t[2], b, sizeof b);
    } else if (mode == FIND_SEARCH || mode == FIND_FILES) {
/* Alt+R, the regular expressions: not in a build without them */
#ifndef XTED_NO_REGEX
#define RX_HINT(txt) { txt, rx, 'r', MOD_ALT },
#else
#define RX_HINT(txt)
#endif
        HintSeg a[] = { { tr("Alt+C Case"), cs, 'c', MOD_ALT }, { tr("Alt+W Word"), wd, 'w', MOD_ALT }, RX_HINT(tr("Alt+R Regex"))
                        { go, -1, KEY_ENTER, 0 }, { tr("Esc cancels"), -1, KEY_ESC, 0 } };
        HintSeg b[] = { { "Alt+C Aa", cs, 'c', MOD_ALT }, { tr("Alt+W Word"), wd, 'w', MOD_ALT },
                        RX_HINT(tr("Alt+R Regex")) { "Esc", -1, KEY_ESC, 0 } };
        HintSeg c[] = { { "Alt+C Aa", cs, 'c', MOD_ALT }, { "Alt+W W", wd, 'w', MOD_ALT },
                        RX_HINT("Alt+R .*") };
#undef RX_HINT

        (void)rx;
        memcpy(t[0], a, sizeof a);
        nt[0] = sizeof a / sizeof a[0];
        memcpy(t[1], b, sizeof b);
        nt[1] = sizeof b / sizeof b[0];
        memcpy(t[2], c, sizeof c);
        nt[2] = sizeof c / sizeof c[0];
    } else if (e->prompt_browse) {
        HintSeg a[] = { { tr("Tab browses folders"), -1, KEY_TAB, 0 },
                        { tr("Enter saves"), -1, KEY_ENTER, 0 },
                        { tr("Esc cancels"), -1, KEY_ESC, 0 } };
        HintSeg b[] = { { tr("Tab browses"), -1, KEY_TAB, 0 }, { "Esc", -1, KEY_ESC, 0 } };
        HintSeg c[] = { { tr("Tab browses"), -1, KEY_TAB, 0 } };

        memcpy(t[0], a, sizeof a);
        nt[0] = 3;
        memcpy(t[1], b, sizeof b);
        nt[1] = 2;
        memcpy(t[2], c, sizeof c);
        nt[2] = 1;
    } else {
        return 0;
    }
    for (k = 0; k < 3; k++)
        if (hint_cols(t[k], nt[k]) <= room) {
            for (i = 0; i < nt[k]; i++)
                g[i] = t[k][i];
            *n = nt[k];
            return hint_cols(t[k], nt[k]);
        }
    return 0;
}

/* ---- the keys of the message row ------------------------------------------ */

/* A button of the message row: a command (its first key is what a click sends) or a key. */
typedef struct {
    const char *id;         /* command id, or NULL for the key below */
    const char *what;       /* what it does (N_), "" for the key alone */
    uint32_t code;
    int mods;
    int hot;                /* shown brighter (Save with changes to save) */
    const char *label;      /* shown in place of the key's name (an answer's letter), or NULL */
} Hint;

#define HINT_HITS 32
static struct { int x0, x1, y; Key key; } hits[HINT_HITS];
static size_t nhits;

int render_hint_key(int x, int y, Key *k)
{
    size_t i;

    for (i = 0; i < nhits; i++)
        if (y == hits[i].y && x >= hits[i].x0 && x < hits[i].x1) {
            *k = hits[i].key;
            return 1;
        }
    return 0;
}

static struct { int x, y, on; } press;

void render_hint_press(int x, int y, int on)
{
    press.x = x;
    press.y = y;
    press.on = on;
}

static size_t hint_add(Hint *h, size_t n, size_t max, const char *id, const char *what)
{
    size_t k;

    for (k = 0; k < n && k < max; k++)
        if (h[k].id && strcmp(h[k].id, id) == 0)
            return n;                   /* already there */
    if (n < max) {
        memset(&h[n], 0, sizeof h[n]);
        h[n].id = id;
        h[n].what = what;
    }
    return n + 1;
}

static size_t hint_key(Hint *h, size_t n, size_t max, uint32_t code, const char *what)
{
    if (n < max) {
        memset(&h[n], 0, sizeof h[n]);
        h[n].code = code;
        h[n].what = what;
    }
    return n + 1;
}

/* What the user can do now, most useful first: the answers of a question, the suggestions, a
 * list, a selection, a read-only page, editing. */
static size_t context_hints(const Editor *e, Hint *h, size_t max)
{
    size_t n = 0;
    int md = e->doc->syn && strcmp(syn_name(e->doc->syn), "Markdown") == 0 && !e->doc->readonly;

    if (e->asking) {
        /* the answers, with the letter typed in the language of the interface (y for s) */
        static const struct { char c; const char *key, *what; } ans[] = {
            { 's', N_("y"), N_("yes") }, { 'n', "n", N_("no") }, { 't', N_("a"), N_("save all") },
            { 'r', "r", N_("reload") }, { 'i', "i", N_("ignore") },
        };
        const char *c;
        size_t k;

        for (c = e->asking; *c; c++) {
            n = hint_key(h, n, max, (uint32_t)(unsigned char)*c, "");
            for (k = 0; k < sizeof ans / sizeof ans[0] && n <= max; k++)
                if (ans[k].c == *c) {
                    h[n - 1].label = tr(ans[k].key);
                    h[n - 1].what = ans[k].what;
                }
        }
        return hint_key(h, n, max, KEY_ESC, N_("cancel"));
    }
    if (e->ted && e->ted->mode == TED_PALETTE) {
        n = hint_key(h, n, max, KEY_ENTER, N_("choose"));
        n = hint_key(h, n, max, KEY_TAB, N_("adjust"));
        n = hint_key(h, n, max, '#', N_("#hex"));
        return hint_key(h, n, max, KEY_ESC, N_("cancel"));
    }
    if (e->ted) {
        n = hint_key(h, n, max, KEY_ENTER, N_("palette"));
        n = hint_key(h, n, max, KEY_LEFT, "");
        n = hint_key(h, n, max, KEY_RIGHT, N_("adjust"));
        n = hint_key(h, n, max, KEY_TAB, N_("H/S/L"));
        n = hint_key(h, n, max, '#', N_("#hex"));
        n = hint_key(h, n, max, KEY_DEL, N_("reset"));
        n = hint_add(h, n, max, "save", N_("save"));
        n = hint_add(h, n, max, "undo", N_("undo"));
        return hint_key(h, n, max, KEY_ESC, N_("close"));
    }
    if (e->sel_mode && !e->picker.on && e->find.mode == FIND_OFF) {
        n = hint_key(h, n, max, 'y', N_("copy"));
        n = hint_key(h, n, max, 'd', N_("cut"));
        n = hint_key(h, n, max, 'p', N_("paste"));
        n = hint_key(h, n, max, 'V', e->sel_mode == 2 ? N_("characters") : N_("lines"));
        n = hint_key(h, n, max, KEY_ESC, N_("done"));
        return hint_key(h, n, max, KEY_DEL, N_("delete"));
    }
    if (e->resize_mode) {
        n = hint_key(h, n, max, KEY_LEFT, "");
        n = hint_key(h, n, max, KEY_RIGHT, "");
        n = hint_key(h, n, max, KEY_UP, "");
        n = hint_key(h, n, max, KEY_DOWN, "");
        return hint_key(h, n, max, KEY_ESC, N_("done"));
    }
    if (e->comp.on) {
        n = hint_key(h, n, max, KEY_TAB, N_("accept"));
        n = hint_key(h, n, max, KEY_UP, "");
        n = hint_key(h, n, max, KEY_DOWN, "");
        return hint_key(h, n, max, KEY_ESC, N_("close"));
    }
    if (e->kmode == KM_SET || e->kmode == KM_ADD || e->kmode == KM_TEST)
        return hint_key(h, n, max, KEY_ESC, e->kmode == KM_TEST ? N_("done") : N_("cancel"));
    if (e->picker.on && e->picker_kind == PK_MACROS) {
        n = hint_key(h, n, max, KEY_ENTER, N_("play"));
        n = hint_key(h, n, max, KEY_DEL, N_("delete"));
        return hint_key(h, n, max, KEY_ESC, N_("close"));
    }
    if (e->picker.on && e->picker_kind == PK_AIMODELS) {
        n = hint_key(h, n, max, KEY_ENTER, N_("use"));
        n = hint_key(h, n, max, KEY_INS, N_("add"));
        n = hint_key(h, n, max, CTRL('e'), N_("command"));
        n = hint_key(h, n, max, KEY_DEL, N_("remove"));
        return hint_key(h, n, max, KEY_ESC, N_("close"));
    }
    if (e->picker.on && e->picker_kind == PK_CMDLIST) {
        n = hint_key(h, n, max, KEY_ENTER, N_("run"));
        n = hint_key(h, n, max, CTRL('e'), N_("edit"));
        n = hint_key(h, n, max, KEY_INS, N_("keep"));
        n = hint_key(h, n, max, KEY_DEL, N_("remove"));
        return hint_key(h, n, max, KEY_ESC, N_("close"));
    }
    if (e->picker.on && e->picker_kind == PK_FORMATTER) {
        n = hint_key(h, n, max, KEY_ENTER, N_("use"));
        n = hint_key(h, n, max, CTRL('e'), N_("edit"));
        return hint_key(h, n, max, KEY_ESC, N_("close"));
    }
    if (e->picker.on && e->picker_kind == PK_SAVEDIR) {
        n = hint_key(h, n, max, KEY_ENTER, N_("choose"));
        n = hint_key(h, n, max, KEY_INS, N_("new folder"));
        n = hint_key(h, n, max, KEY_BACKSPACE, N_("up"));
        return hint_key(h, n, max, KEY_ESC, N_("back"));
    }
    if (e->picker.on && e->picker_kind == PK_KEYS) {
        n = hint_key(h, n, max, KEY_ENTER, N_("change"));
        n = hint_key(h, n, max, KEY_INS, N_("add"));
        n = hint_key(h, n, max, KEY_DEL, N_("remove"));
        n = hint_key(h, n, max, CTRL('r'), N_("default"));
        return hint_key(h, n, max, KEY_ESC, N_("close"));
    }
    if (e->picker.on) {
        n = hint_key(h, n, max, KEY_ENTER, N_("choose"));
        n = hint_key(h, n, max, KEY_UP, "");
        n = hint_key(h, n, max, KEY_DOWN, "");
        if (e->picker_kind == PK_CLIPS)
            n = hint_key(h, n, max, KEY_DEL, N_("remove"));
        /* in the list of the themes Esc also takes the preview back */
        return hint_key(h, n, max, KEY_ESC, e->picker_kind == PK_THEMES ? N_("cancel") : N_("close"));
    }
    if (e->snip.on) {
        n = hint_key(h, n, max, KEY_TAB, N_("next field"));
        return hint_key(h, n, max, KEY_ESC, N_("done"));
    }
    if (e->peek && e->sidebar_on && e->sidebar_focus) {
        n = hint_key(h, n, max, KEY_ENTER, N_("open"));
        return hint_key(h, n, max, KEY_ESC, N_("back to the text"));
    }
    if (e->doc->img) {
        n = hint_key(h, n, max, '+', "");
        n = hint_key(h, n, max, '-', N_("zoom"));
        n = hint_key(h, n, max, '0', N_("fit"));
        n = hint_key(h, n, max, '1', "1:1");
        n = hint_key(h, n, max, KEY_PGDN, N_("next image"));
        n = hint_key(h, n, max, KEY_TAB, N_("checkerboard"));
        if (e->viewer)
            return hint_key(h, n, max, 'q', N_("quit"));
        return hint_add(h, n, max, "hex", N_("bytes"));
    }
    if (e->doc->hex && !e->viewer) {
        n = hint_key(h, n, max, KEY_TAB, N_("column"));
        n = hint_add(h, n, max, "toggle_overwrite", N_("ins/ovr"));
        n = hint_add(h, n, max, "goto_line", N_("offset"));
        n = hint_add(h, n, max, "find", N_("find"));
        n = hint_add(h, n, max, "save", N_("save"));
        return hint_add(h, n, max, "hex", N_("text"));
    }
    if (e->viewer) {
        n = hint_add(h, n, max, "find", N_("find"));
        n = hint_key(h, n, max, ' ', N_("page"));
        return hint_key(h, n, max, 'q', N_("quit"));
    }
    if (e->ai.prop && e->doc == e->ai.prop) {
        if (e->ai.neu)
            n = hint_key(h, n, max, KEY_ENTER, N_("apply"));
        return hint_key(h, n, max, KEY_ESC, e->ai.on ? N_("stop") : N_("discard"));
    }
    if (e->ai.compose && e->doc == e->ai.compose) {
        n = hint_key(h, n, max, KEY_ENTER, N_("send"));
        /* Windows Terminal keeps Alt+Enter for full screen */
        if (n <= max)
#ifdef _WIN32
            h[n - 1].mods = MOD_CTRL;
#else
            h[n - 1].mods = MOD_ALT;
#endif
        n = hint_key(h, n, max, KEY_ESC, N_("close"));
        n = hint_key(h, n, max, KEY_UP, N_("previous"));
        if (n <= max)
            h[n - 1].mods = MOD_ALT;
        return n;
    }
    if (e->ai.chatdoc && e->doc == e->ai.chatdoc) {
        n = hint_key(h, n, max, KEY_ENTER, N_("message, or code into the file"));
        if (e->ai.on)
            n = hint_key(h, n, max, KEY_ESC, N_("stop"));
        n = hint_add(h, n, max, "ai_new_chat", N_("new chat"));
        n = hint_add(h, n, max, "ai_chat_side", e->cfg.ai_side == 1 ? N_("below") : N_("beside"));
        return hint_add(h, n, max, "ai_chat", N_("close"));
    }
    if (e->sidebar_on && e->sidebar_focus) {
        n = hint_key(h, n, max, KEY_ENTER, N_("open"));
        n = hint_add(h, n, max, "new_file", N_("new file"));
        n = hint_key(h, n, max, KEY_F7, N_("new folder"));
        n = hint_key(h, n, max, KEY_F2, N_("rename"));
        n = hint_key(h, n, max, KEY_DEL, N_("delete"));
        n = hint_key(h, n, max, KEY_LEFT, N_("close folder"));
        n = hint_key(h, n, max, KEY_ESC, N_("back to the text"));
        n = hint_add(h, n, max, "toggle_tree", N_("hide"));
        n = hint_key(h, n, max, KEY_UP, "");
        return hint_key(h, n, max, KEY_DOWN, "");
    }
    if (e->nxc > 0) {
        n = hint_add(h, n, max, "cursor_next", N_("next occurrence"));
        n = hint_add(h, n, max, "cursor_all", N_("all"));
        n = hint_key(h, n, max, KEY_ESC, N_("one cursor"));
        n = hint_add(h, n, max, "copy", N_("copy"));
        return hint_add(h, n, max, "undo", N_("undo"));
    }
    if (edit_sel_active(e)) {
        n = hint_add(h, n, max, "copy", N_("copy"));
        n = hint_add(h, n, max, "cut", N_("cut"));
        /* Markdown: the formatting works on the selection */
        if (md) {
            n = hint_add(h, n, max, "md_bold", N_("bold"));
            n = hint_add(h, n, max, "md_italic", N_("italic"));
            n = hint_add(h, n, max, "md_code", N_("code"));
            n = hint_add(h, n, max, "md_link", N_("link"));
        }
        n = hint_add(h, n, max, "comment", N_("comment"));
        n = hint_key(h, n, max, KEY_TAB, N_("indent"));
        n = hint_add(h, n, max, "cursor_next", N_("next occurrence"));
        n = hint_add(h, n, max, "find", N_("find"));
        return hint_add(h, n, max, "palette", N_("commands"));
    }
    if (e->doc->readonly) {
        n = hint_add(h, n, max, "close_buffer", N_("close"));
        n = hint_add(h, n, max, "find", N_("find"));
        n = hint_add(h, n, max, "palette", N_("commands"));
        n = hint_add(h, n, max, "help", N_("help"));
        return hint_add(h, n, max, "quit", N_("quit"));
    }
    n = hint_add(h, n, max, "save", N_("save"));
    if (n <= max)
        h[n - 1].hot = e->doc->buf.modified;
    /* what the language of the document adds */
    {
        const char *lang = e->doc->syn ? syn_name(e->doc->syn) : "";

        if (md) {
            /* writing Markdown: open, then the formatting, before the keys of every file */
            n = hint_add(h, n, max, "quick_open", N_("open"));
            n = hint_add(h, n, max, "md_bold", N_("bold"));
            n = hint_add(h, n, max, "md_italic", N_("italic"));
            n = hint_add(h, n, max, "md_code", N_("code"));
            n = hint_add(h, n, max, "md_link", N_("link"));
            n = hint_add(h, n, max, "md_h1", N_("heading"));
            n = hint_add(h, n, max, "md_list", N_("list"));
            n = hint_add(h, n, max, "md_preview", N_("preview"));
        } else if (strcmp(lang, "JSON") == 0) {
            n = hint_add(h, n, max, "json_format", N_("format"));
            n = hint_add(h, n, max, "json_check", N_("check"));
        } else if (syn_rule_count(e->doc->syn) > 0) {
            n = hint_add(h, n, max, "symbols", N_("symbols"));
            n = hint_add(h, n, max, "goto_tag", N_("definition"));
        }
    }
    n = hint_add(h, n, max, "quit", N_("quit"));
    n = hint_add(h, n, max, "palette", N_("commands"));
    n = hint_add(h, n, max, "help", N_("help"));
    n = hint_add(h, n, max, "find", N_("find"));
    n = hint_add(h, n, max, "quick_open", N_("open"));
    n = hint_add(h, n, max, "undo", N_("undo"));
    n = hint_add(h, n, max, "buffers", N_("buffers"));
    n = hint_add(h, n, max, "toggle_tree", N_("files"));
    n = hint_add(h, n, max, "symbols", N_("symbols"));
    return hint_add(h, n, max, "goto_line", N_("line"));
}

/* The short name of a key, as nano writes it: ^S for Ctrl+S, M-x for Alt+X, S- for Shift. */
static void key_short(char *s)
{
    static const char *const from[] = { "Ctrl+", "Alt+", "Shift+" }, *const to[] = { "^", "M-", "S-" };
    size_t i;
    char *p;

    for (i = 0; i < 3; i++)
        while ((p = strstr(s, from[i])) != NULL) {
            size_t fl = strlen(from[i]), tl = strlen(to[i]);

            memcpy(p, to[i], tl);
            memmove(p + tl, p + fl, strlen(p + fl) + 1);
            if (i == 1 && p[tl] >= 'A' && p[tl] <= 'Z' && p[tl + 1] == '\0')
                p[tl] = (char)(p[tl] - 'A' + 'a');     /* M-x: Alt+letter in lower case */
        }
}

/* Fills the labels of the buttons of h (short key names when shortk) and their widths; a button
 * that cannot be shown (a command that does not exist) has width 0. Returns how many have one. */
static size_t hint_labels(const Editor *e, const Hint *h, size_t n, int shortk, char (*lab)[96],
                          Key *key, size_t *w, size_t *kl)
{
    size_t i, shown = 0;

    for (i = 0; i < n; i++) {
        char ks[48];
        int cmd = h[i].id ? command_by_id(h[i].id) : -1;

        w[i] = 0;
        if (h[i].id) {
            if (cmd < 0)
                continue;
            if (!keymap_first(&e->km, cmd, &key[i])) {
                /* a command with no key: the button has its name only, a click runs it */
                key[i].code = KEY_CMD;
                key[i].mods = cmd;
                kl[i] = 0;
                snprintf(lab[i], sizeof lab[i], "%s", tr(h[i].what));
                w[i] = utf8_cols(lab[i], strlen(lab[i]), strlen(lab[i]), 8);
                continue;
            }
        } else {
            key[i].code = h[i].code;
            key[i].mods = h[i].mods;
        }
        if (h[i].label) {
            snprintf(ks, sizeof ks, "%s", h[i].label);
        } else {
            key_format(key[i], 1, ks, sizeof ks);
            if (shortk)
                key_short(ks);
        }
        kl[i] = strlen(ks);
        snprintf(lab[i], sizeof lab[i], "%s%s%s", ks, h[i].what[0] ? " " : "", h[i].what[0] ? tr(h[i].what) : "");
        w[i] = utf8_cols(lab[i], strlen(lab[i]), strlen(lab[i]), 8);
    }
    for (i = 0; i < n; i++)
        shown += w[i] > 0;
    return shown;
}

/* How many of the buttons fit in [from, cols), in order: their total width in *total, the end of
 * the last one in *take, the number in the return. */
static size_t hint_fit(const size_t *w, size_t n, size_t from, size_t cols, int right, size_t *total,
                       size_t *take)
{
    size_t i, fit = 0;

    *total = *take = 0;
    for (i = 0; i < n; i++) {
        if (!w[i])
            continue;
        if (from + (right ? 3 : 0) + *total + (*take ? 2 : 0) + w[i] + (right ? 1 : 0) > cols)
            break;
        *total += (*take ? 2 : 0) + w[i];
        *take = i + 1;
        fit++;
    }
    return fit;
}

/* Draws the buttons of h that fit in [from, cols) of screen row y (from is the column the output
 * is at), left-aligned or against the right edge with a gap of 3 after what is there, and
 * remembers where they are for the mouse; when they do not all fit the keys get their short names
 * (^S, M-x) when not even half fit, if that shows more. Returns the columns used. */
static size_t draw_hints(SBuf *o, const Editor *e, const Hint *h, size_t n, size_t from, size_t cols,
                         int right, int y)
{
    char lab[HINT_HITS][96];
    Key key[HINT_HITS];
    size_t w[HINT_HITS], kl[HINT_HITS], i, total, take, x, shown;

    if (n > HINT_HITS)
        n = HINT_HITS;
    shown = hint_labels(e, h, n, 0, lab, key, w, kl);
    /* a narrow row, where not even half of them fit: the short names */
    if (hint_fit(w, n, from, cols, right, &total, &take) * 2 < shown) {
        char slab[HINT_HITS][96];
        size_t sw[HINT_HITS], skl[HINT_HITS], stotal, stake;

        hint_labels(e, h, n, 1, slab, key, sw, skl);
        if (hint_fit(sw, n, from, cols, right, &stotal, &stake) > hint_fit(w, n, from, cols, right, &total, &take)) {
            memcpy(lab, slab, sizeof lab);
            memcpy(w, sw, sizeof w);
            memcpy(kl, skl, sizeof kl);
            total = stotal;
            take = stake;
        }
    }
    if (!total)
        return 0;
    x = right ? cols - total - 1 : from;
    if (x > from)
        spaces(o, x - from);
    for (i = 0; i < take; i++) {
        if (!w[i])
            continue;
        if (x > (right ? cols - total - 1 : from)) {
            sbuf_adds(o, "  ");
            x += 2;
        }
        /* the key bright, what it does dim (bright too for a hot one); in reverse while held */
        {
            int held = press.on && press.y == y && press.x >= (int)x && press.x < (int)(x + w[i]);

            sbuf_adds(o, held ? "\x1b[7m\x1b[1m" : "\x1b[1m");
            sbuf_add(o, lab[i], kl[i]);
            sbuf_adds(o, h[i].hot || held ? "\x1b[22m" : "\x1b[22m\x1b[2m");
            sbuf_adds(o, lab[i] + kl[i]);
            sbuf_adds(o, held ? "\x1b[22m\x1b[27m" : "\x1b[22m");
        }
        if (nhits < HINT_HITS) {
            hits[nhits].x0 = (int)x;
            hits[nhits].x1 = (int)(x + w[i]);
            hits[nhits].y = y;
            hits[nhits++].key = key[i];
        }
        x += w[i];
    }
    return x - from;
}

static void keys_row(SBuf *o, const Editor *e, size_t from, size_t cols, int right, int y)
{
    Hint h[HINT_HITS];
    size_t n = context_hints(e, h, HINT_HITS);

    draw_hints(o, e, h, n < HINT_HITS ? n : HINT_HITS, from, cols, right, y);
}

/* The key bar in a row of its own (keybar = line), above the message row. */
static void keybar_row(SBuf *o, const Editor *e)
{
    if (!e->prompt_on)
        keys_row(o, e, 0, (size_t)e->cols, 0, e->rows - 2);
    sbuf_adds(o, "\x1b[K");
}

static int rgb_light(Rgb c)
{
    return c.r * 299 + c.g * 587 + c.b * 114 > 140 * 1000;
}

/* Colours of a block that stands out (the message, the new version on the status bar): bold
 * on back, the text the darker or the lighter of the theme's two colours, whichever reads;
 * reverse video without colours. */
static void badge_on(SBuf *o, const Editor *e, Rgb back)
{
    const Theme *t = e->theme;

    if (e->color_depth == COLOR_NONE) {
        sbuf_adds(o, "\x1b[7m\x1b[1m");
    } else {
        Rgb ink, dark = { 0x10, 0x10, 0x10 }, light = { 0xf0, 0xf0, 0xf0 };

        if (t->has_bg) {
            int fl = rgb_light(t->fg), bl = rgb_light(t->bg);

            if (fl != bl) {
                dark = fl ? t->bg : t->fg;
                light = fl ? t->fg : t->bg;
            }
        }
        ink = rgb_light(back) ? dark : light;
        theme_bg(o, e->color_depth, back);
        theme_fg(o, e->color_depth, ink);
        sbuf_adds(o, "\x1b[1m");
    }
}

/* The message as a block that stands out from the keys beside it, on the colour of the theme's
 * keywords (of removed lines for an error). Returns its width. */
static size_t msg_block(SBuf *o, const Editor *e, size_t cols)
{
    const Theme *t = e->theme;
    size_t used;

    if (cols < 3)
        return fit_cols(o, e->msg, strlen(e->msg), cols);
    badge_on(o, e, e->msg_err ? t->git_del : t->cls[SC_KEYWORD]);
    sbuf_adds(o, " ");
    used = fit_cols(o, e->msg, strlen(e->msg), cols - 2) + 2;
    sbuf_adds(o, " \x1b[0m");
    base_on(o, e, t->bg);
    return used;
}

static void message_row(SBuf *o, const Editor *e, int *pcol)
{
    size_t cols = (size_t)e->cols;

    *pcol = -1;
    if (e->prompt_on) {
        const char *t = e->prompt_text;
        size_t tl = e->prompt_len, start = 0;
        size_t cur = tl - (e->prompt_back < tl ? e->prompt_back : tl);
        size_t lw = fit_cols(o, e->prompt_label, strlen(e->prompt_label), cols);
        size_t avail = cols > lw + 1 ? cols - lw - 1 : 0;
        size_t cw = utf8_cols(t, cur, cur, 8), tw;

        /* too long for the row: start later, so that the cursor stays in view */
        while (cw > avail && start < cur) {
            uint32_t cp;

            start += (size_t)utf8_decode(t + start, tl - start, &cp);
            cw -= (size_t)cp_width(cp);
        }
        tw = fit_cols(o, t + start, tl - start, avail);
        *pcol = (int)(lw + cw);
        {
            size_t iw = utf8_cols(e->prompt_info, strlen(e->prompt_info), strlen(e->prompt_info), 8);
            size_t used = lw + (tw < avail ? tw : avail), room, hw, i, n = 0;
            HintSeg g[HINT_MAXSEG];
            int info = e->prompt_info[0] != '\0';

            room = cols > used + (info ? iw + 2 : 0) + 3 ? cols - used - (info ? iw + 2 : 0) - 3 : 0;
            hw = find_hint(e, room, g, &n);
            if (hw > 0 || (info && cols > used + iw + 2)) {
                size_t block = hw + (hw && info ? 2 : 0) + (info ? iw : 0);

                size_t hx = cols - block - 1;

                spaces(o, cols - used - block - 1);
                sbuf_adds(o, "\x1b[2m");
                for (i = 0; i < n; i++) {
                    size_t sw = utf8_cols(g[i].txt, strlen(g[i].txt), strlen(g[i].txt), 8);

                    if (i) {
                        sbuf_adds(o, "  ");
                        hx += 2;
                    }
                    /* each hint of the search bar is a button too */
                    if (g[i].code && nhits < HINT_HITS) {
                        hits[nhits].x0 = (int)hx;
                        hits[nhits].x1 = (int)(hx + sw);
                        hits[nhits].y = e->rows - 1;
                        hits[nhits].key.code = g[i].code;
                        hits[nhits++].key.mods = g[i].mods;
                    }
                    hx += sw;
                    if (g[i].on == 1)
                        sbuf_adds(o, "\x1b[22m\x1b[1m");
                    sbuf_adds(o, g[i].txt);
                    if (g[i].on == 1)
                        sbuf_adds(o, "\x1b[22m\x1b[2m");
                }
                if (info) {
                    sbuf_adds(o, hw ? "  " : "");
                    sbuf_adds(o, e->prompt_info);
                }
                sbuf_adds(o, "\x1b[22m");
                sbuf_adds(o, "\x1b[K");
                return;
            }
            {
                /* a prompt with no hints of its own: Enter and Esc as buttons */
                Hint ph[2];

                memset(ph, 0, sizeof ph);
                ph[0].code = KEY_ENTER;
                ph[0].what = N_("ok");
                ph[1].code = KEY_ESC;
                ph[1].what = N_("cancel");
                if (used + 3 < cols)
                    draw_hints(o, e, ph, 2, used, cols, 1, e->rows - 1);
            }
        }
    } else if (e->msg[0]) {
        /* the message on the left, the keys on the right when there is room */
        size_t used = msg_block(o, e, cols);

        if (used + 3 < cols && e->keybar == KEYBAR_MESSAGE)
            keys_row(o, e, used, cols, 1, e->rows - 1);
    } else if (e->keybar == KEYBAR_MESSAGE) {
        keys_row(o, e, 0, cols, 0, e->rows - 1);
    }
    sbuf_adds(o, "\x1b[K");
}

static const Win *win_at(Win *const *wins, size_t n, int x, int y)
{
    size_t i;

    for (i = 0; i < n; i++)
        if (x >= wins[i]->x && x < wins[i]->x + wins[i]->w && y >= wins[i]->y &&
            y < wins[i]->y + wins[i]->h)
            return wins[i];
    return NULL;
}

/* A palette row: marker, name in bold, the value of a setting (highlighted while it is on) and
 * the shortcut in the colour of comments, the last two in columns shared by all rows. */
static void palette_row(SBuf *o, const Editor *e, const char *it, int sel, size_t *used)
{
    size_t cols = (size_t)e->cols, w1 = (size_t)e->pal_w1, w2 = (size_t)e->pal_w2;
    size_t w3 = (size_t)e->pal_w3, base;
    const char *name = it + 1, *v = strchr(name, '\x1f'), *key, *vend;
    int color = e->color_depth != COLOR_NONE && !sel;
    size_t u;

    if (!v)
        return;
    v++;
    vend = strchr(v, '\x1f');
    key = vend ? vend + 1 : v + strlen(v);
    if (!vend)
        vend = key;
    /* the marker: a filled circle for a setting that is on, an empty one for one that is off */
    if (it[0] == '1') {
        if (color)
            theme_fg(o, e->color_depth, e->theme->cls[SC_KEYWORD]);
        sbuf_adds(o, e->glyphs == GLYPHS_ASCII ? "* " : "\xe2\x97\x8f ");
    } else if (it[0] == '0') {
        sbuf_adds(o, e->glyphs == GLYPHS_ASCII ? "o " : "\xe2\x97\x8b ");
    } else {
        sbuf_adds(o, "  ");
    }
    if (color)
        fg_back(o, e);
    *used += 2;
    base = *used;
    /* the shortcuts are kept whole: a long name gives way */
    if (*used + w1 + 2 + w2 + 2 + w3 > cols && cols > *used + 2 + w2 + 2 + w3 + 12)
        w1 = cols - (*used + 2 + w2 + 2 + w3);
    sbuf_adds(o, "\x1b[1m");
    u = fit_cols(o, name, (size_t)(v - 1 - name), *used + w1 + 2 + w2 > cols ? cols - *used : w1);
    sbuf_adds(o, "\x1b[22m");
    *used += u;
    if (base + w1 + 2 + w2 > cols)
        return;                 /* too narrow for the columns: the name alone */
    spaces(o, w1 - u + 2);
    *used += w1 - u + 2;
    if (it[0] == '1' || it[0] == ' ') {
        sbuf_adds(o, "\x1b[1m");
        if (color)
            theme_fg(o, e->color_depth, e->theme->cls[SC_KEYWORD]);
    }
    u = fit_cols(o, v, (size_t)(vend - v), w2);
    if (color)
        fg_back(o, e);
    sbuf_adds(o, "\x1b[22m");
    spaces(o, w2 - u + 2);
    *used += w2 + 2;
    sbuf_adds(o, sel || e->color_depth == COLOR_NONE ? "\x1b[2m" : "");
    if (color)
        theme_fg(o, e->color_depth, e->theme->cls[SC_COMMENT]);
    *used += fit_cols(o, key, strlen(key), cols - *used);
    if (color)
        fg_back(o, e);
    else
        sbuf_adds(o, "\x1b[22m");
}

/* A row of the symbol list: a letter for the kind in the colour of its class, the name in bold,
 * the parameters in the colour of strings and the line number in that of comments, each in a
 * column as wide as the widest of all rows (the parameters give way on a narrow screen). */
static void symbol_row(SBuf *o, const Editor *e, const char *it, int sel, size_t *used)
{
    static const char kinds[] = "cfmpk";
    static const int cls[] = { SC_TYPE, SC_KEYWORD, SC_KEYWORD, SC_NUMBER, SC_CONSTANT };
    size_t cols = (size_t)e->cols, w1 = (size_t)e->pal_w1, w2 = (size_t)e->pal_w2;
    size_t w3 = (size_t)e->pal_w3, u;
    const char *name = it + 1, *a = strchr(name, '\x1f'), *l = a ? strchr(a + 1, '\x1f') : NULL;
    const char *k = strchr(kinds, it[0]);
    int color = e->color_depth != COLOR_NONE && !sel;

    if (!l) {
        *used += fit_cols(o, it, strlen(it), cols - *used);
        return;
    }
    if (color && k && it[0])
        theme_fg(o, e->color_depth, e->theme->cls[cls[k - kinds]]);
    sbuf_add(o, it, 1);
    if (color)
        fg_back(o, e);
    sbuf_adds(o, " ");
    *used += 2;
    if (*used + w1 + 2 + w3 + 2 > cols)
        w1 = cols > *used + 2 + w3 + 2 + 8 ? cols - *used - 2 - w3 - 2 : 8;
    if (*used + w1 + 2 + w2 + 2 + w3 > cols)
        w2 = cols > *used + w1 + 2 + 2 + w3 ? cols - *used - w1 - 2 - 2 - w3 : 0;
    sbuf_adds(o, "\x1b[1m");
    u = fit_cols(o, name, (size_t)(a - name), w1);
    sbuf_adds(o, "\x1b[22m");
    spaces(o, w1 - u + 2);
    *used += w1 + 2;
    if (color)
        theme_fg(o, e->color_depth, e->theme->cls[SC_STRING]);
    u = fit_cols(o, a + 1, (size_t)(l - a - 1), w2);
    if (color)
        fg_back(o, e);
    spaces(o, w2 - u + 2);
    *used += w2 + 2;
    sbuf_adds(o, sel || e->color_depth == COLOR_NONE ? "\x1b[2m" : "");
    if (color)
        theme_fg(o, e->color_depth, e->theme->cls[SC_COMMENT]);
    spaces(o, w3 > strlen(l + 1) ? w3 - strlen(l + 1) : 0);
    *used += (w3 > strlen(l + 1) ? w3 - strlen(l + 1) : 0);
    *used += fit_cols(o, l + 1, strlen(l + 1), cols > *used ? cols - *used : 0);
    if (color)
        fg_back(o, e);
    else
        sbuf_adds(o, "\x1b[22m");
}

/* A row of the "save where" list: the kind of file in bold, the scope in the keyword colour, the
 * note in that of strings and the path in that of comments, in columns shared by all rows. */
static void savecfg_row(SBuf *o, const Editor *e, const char *it, int sel, size_t *used)
{
    size_t cols = (size_t)e->cols, w[3], i, u;
    const char *f[4], *c = it;
    static const int cls[3] = { SC_KEYWORD, SC_STRING, SC_COMMENT };
    int color = e->color_depth != COLOR_NONE && !sel;

    w[0] = (size_t)e->pal_w1;
    w[1] = (size_t)e->pal_w2;
    w[2] = (size_t)e->pal_w3;
    for (i = 0; i < 4; i++) {
        f[i] = c;
        c = i < 3 ? strchr(c, '\x1f') : NULL;
        if (i < 3 && !c) {
            *used += fit_cols(o, it, strlen(it), cols - *used);
            return;
        }
        if (c)
            c++;
    }
    /* on a narrow screen the note, then the scope, give way to the path */
    while (*used + w[0] + 2 + w[1] + 2 + w[2] + 2 + 6 > cols && (w[1] || w[2])) {
        if (w[2])
            w[2] = w[2] > 8 ? w[2] - 8 : 0;
        else
            w[1] = w[1] > 8 ? w[1] - 8 : 0;
    }
    for (i = 0; i < 3; i++) {
        const char *end = strchr(f[i], '\x1f');

        if (i == 0)
            sbuf_adds(o, "\x1b[1m");
        else if (color)
            theme_fg(o, e->color_depth, e->theme->cls[cls[i - 1]]);
        u = fit_cols(o, f[i], (size_t)(end - f[i]), w[i]);
        if (i == 0)
            sbuf_adds(o, "\x1b[22m");
        else if (color)
            fg_back(o, e);
        if (w[i]) {
            spaces(o, w[i] - u + 2);
            *used += w[i] + 2;
        }
    }
    sbuf_adds(o, sel || e->color_depth == COLOR_NONE ? "\x1b[2m" : "");
    if (color)
        theme_fg(o, e->color_depth, e->theme->cls[cls[2]]);
    *used += fit_cols(o, f[3], strlen(f[3]), cols > *used ? cols - *used : 0);
    if (color)
        fg_back(o, e);
    else
        sbuf_adds(o, "\x1b[22m");
}

/* A row of the buffer list: the name in bold, the path in the colour of comments, in a column as
 * wide as the longest name. */
static void buffer_row(SBuf *o, const Editor *e, const char *it, int rev, size_t *used)
{
    size_t cols = (size_t)e->cols, w1 = (size_t)e->pal_w1, u;
    const char *sep = strchr(it, '\x1f');
    int color = e->color_depth != COLOR_NONE && !rev;

    if (!sep) {
        *used += fit_cols(o, it, strlen(it), cols - *used);
        return;
    }
    if (*used + w1 + 2 + 10 > cols)
        w1 = cols > *used + 2 + 10 ? cols - *used - 2 - 10 : 0;
    sbuf_adds(o, "\x1b[1m");
    u = fit_cols(o, it, (size_t)(sep - it), w1);
    sbuf_adds(o, "\x1b[22m");
    spaces(o, w1 - u + 2);
    *used += w1 + 2;
    sbuf_adds(o, rev || e->color_depth == COLOR_NONE ? "\x1b[2m" : "");
    if (color)
        theme_fg(o, e->color_depth, e->theme->cls[SC_COMMENT]);
    *used += fit_cols(o, sep + 1, strlen(sep + 1), cols > *used ? cols - *used : 0);
    if (color)
        fg_back(o, e);
    else
        sbuf_adds(o, "\x1b[22m");
}

/* A row of the clipboard history: the preview, and its size on the right in the colour of
 * comments. */
static void clip_row(SBuf *o, const Editor *e, const char *it, int rev, size_t *used)
{
    size_t cols = (size_t)e->cols, iw, room;
    const char *sep = strchr(it, '\x1f');
    int color = e->color_depth != COLOR_NONE && !rev;

    if (!sep || cols < *used + 4) {
        *used += fit_cols(o, it, sep ? (size_t)(sep - it) : strlen(it), cols - *used);
        return;
    }
    iw = utf8_cols(sep + 1, strlen(sep + 1), strlen(sep + 1), 0);
    if (*used + iw + 3 + 10 > cols)
        iw = 0;                         /* a narrow screen: the preview only */
    room = cols - *used - (iw ? iw + 3 : 1);
    *used += fit_cols(o, it, (size_t)(sep - it), room);
    if (!iw)
        return;
    spaces(o, cols - *used - iw - 1);
    *used = cols - iw - 1;
    sbuf_adds(o, rev || e->color_depth == COLOR_NONE ? "\x1b[2m" : "");
    if (color)
        theme_fg(o, e->color_depth, e->theme->cls[SC_COMMENT]);
    *used += fit_cols(o, sep + 1, strlen(sep + 1), iw);
    if (color)
        fg_back(o, e);
    else
        sbuf_adds(o, "\x1b[22m");
}

static void picker_row(SBuf *o, const Editor *e, int k)
{
    const Picker *p = &e->picker;
    size_t cols = (size_t)e->cols, used = 0;

    if (k == 0) {
        bar(o, e, BAR_ON);
        sbuf_adds(o, " ");
        used = 1;
        used += fit_cols(o, p->title, strlen(p->title), cols - used);
        sbuf_adds(o, " \xe2\x80\xba ");
        used += 3;
        /* the query is a field in the text's colours: on the bar, whose background is the
         * theme's text colour, the cursor (OSC 12, that same colour) would not be seen */
        if (themed(e))
            base_on(o, e, e->theme->bg);
        else
            sbuf_adds(o, "\x1b[27m");
        used += fit_cols(o, p->query, p->qlen, cols > used ? cols - used : 0);
        if (p->loading) {
            char ind[48];
            size_t n = (size_t)snprintf(ind, sizeof ind, tr(" Loading %c %zu "),
                                        "|/-\\"[p->spin & 3], p->nitems);

            if (cols > used + n) {
                spaces(o, cols - used - n);
                bar(o, e, BAR_ON);
                sbuf_adds(o, ind);
                used = cols;
            }
        }
        spaces(o, cols > used ? cols - used : 0);
        sbuf_adds(o, "\x1b[0m");
    } else {
        size_t pos = p->top + (size_t)k - 1;
        int sel = pos == p->sel && pos < p->nshown;
        int rev = sel && !themed(e);    /* the chosen row is reverse video: no extra colours */

        row_on(o, e, sel);
        sbuf_adds(o, " ");
        used = 1;
        if (pos < p->nshown) {
            const char *it = p->items[p->shown[pos]];

            if (it[0] == PICKER_HEAD) {
                /* a section of the palette */
                sbuf_adds(o, "\x1b[1m");
                used += fit_cols(o, it + 1, strlen(it + 1), cols - used);
                sbuf_adds(o, "\x1b[22m");
            } else if (p->free_row && p->shown[pos] == 0) {
                /* the query itself: "Run: make" */
                sbuf_adds(o, "\x1b[1m");
                used += fit_cols(o, it, strlen(it), cols - used);
                sbuf_adds(o, "\x1b[22m ");
                used += 1;
                used += fit_cols(o, p->query, p->qlen, cols > used ? cols - used : 0);
            } else if (e->picker_kind == PK_COMMANDS || e->picker_kind == PK_KEYS) {
                palette_row(o, e, it, rev, &used);
            } else if (e->picker_kind == PK_SAVECFG) {
                savecfg_row(o, e, it, rev, &used);
            } else if (e->picker_kind == PK_SYMBOLS) {
                symbol_row(o, e, it, rev, &used);
            } else if (e->picker_kind == PK_BUFFERS || e->picker_kind == PK_RECENT ||
                       e->picker_kind == PK_RECOVER || e->picker_kind == PK_SNIPPETS ||
                       e->picker_kind == PK_SNIPDEST || e->picker_kind == PK_SNIPCOPY ||
                       e->picker_kind == PK_AIMODELS || e->picker_kind == PK_CMDLIST ||
                       e->picker_kind == PK_FORMATTER) {
                buffer_row(o, e, it, rev, &used);
            } else if (e->picker_kind == PK_CLIPS) {
                clip_row(o, e, it, rev, &used);
            } else if (e->picker_kind == PK_SAVEDIR && editor_savedir_is_file(e, p->shown[pos])) {
                /* the files are there to see the names taken, the folders to go into */
                int color = e->color_depth != COLOR_NONE && !rev;

                if (color)
                    theme_fg(o, e->color_depth, e->theme->cls[SC_COMMENT]);
                else
                    sbuf_adds(o, "\x1b[2m");
                used += fit_cols(o, it, strlen(it), cols - used);
                if (color)
                    fg_back(o, e);
                else
                    sbuf_adds(o, "\x1b[22m");
            } else {
                used += fit_cols(o, it, strlen(it), cols - used);
            }
        }
        spaces(o, cols - used);
        sbuf_adds(o, "\x1b[0m");
    }
}

/* Rows taken by the picker, query line included. */
int render_picker_height(const Editor *e)
{
    int n = (int)e->picker.nshown;

    if (n > PICKER_ROWS)
        n = PICKER_ROWS;
    if (n > e->rows - 3 - EDITOR_BOTTOM(e))
        n = e->rows - 3 - EDITOR_BOTTOM(e);
    return (n < 1 ? 1 : n) + 1;
}

/* What each row of a pane shows, worked out once a frame: a line (nlines below the text) and,
 * with wrap, its row. */
typedef struct {
    const Win *w;
    size_t *y;
    WrapSeg *g;
    size_t n;
} RowMap;

static RowMap rowmaps[64];
static size_t nrowmaps;

static void rowmaps_build(Win *const *wins, size_t nwins)
{
    size_t i, r;

    for (i = 0; i < nwins && i < 64; i++) {
        const Win *w = wins[i];
        const Buffer *b = &w->doc->buf;
        RowMap *m = &rowmaps[i];
        int ww = win_wrap_w(w), tabw = w->doc->tabw;
        size_t y = w->view.rowoff < b->nlines ? w->view.rowoff : b->nlines - 1;
        WrapSeg g;

        m->w = w;
        m->n = w->h > 1 ? (size_t)w->h - 1 : 0;
        m->y = xmalloc((m->n + 1) * sizeof *m->y);
        m->g = xmalloc((m->n + 1) * sizeof *m->g);
        wrap_nth(&b->lines[y], ww, tabw, ww > 0 ? w->view.rowsub : 0, &g);
        for (r = 0; r < m->n; r++) {
            m->y[r] = y;
            m->g[r] = g;
            if (y >= b->nlines) {
                /* below the text: as fold_nth counts (the start screen takes its rows so) */
                if (w->view.rowoff + r > b->nlines)
                    m->y[r] = w->view.rowoff + r;
                continue;
            }
            if (!wrap_step(&b->lines[y], ww, tabw, &g)) {
                y = fold_next(b, y);
                if (y < b->nlines)
                    wrap_first(&b->lines[y], ww, tabw, &g);
                else
                    y = b->nlines;
            }
        }
    }
    nrowmaps = i;
}

static void rowmaps_free(void)
{
    size_t i;

    for (i = 0; i < nrowmaps; i++) {
        free(rowmaps[i].y);
        free(rowmaps[i].g);
    }
    nrowmaps = 0;
}

static const RowMap *rowmap_of(const Win *w)
{
    size_t i;

    for (i = 0; i < nrowmaps; i++)
        if (rowmaps[i].w == w)
            return &rowmaps[i];
    return NULL;
}

/* Row r of an image pane: two pixels in each cell, the top one as the color of an upper half
 * block and the bottom one as the background; exactly w->w cells. */
/* The panes whose image is drawn with a graphics protocol in this frame: their rows are only
 * the background, under the image. */
static const Win *gfx_wins[GFX_SLOTS];
static int ngfx_wins;

static void img_row(SBuf *o, const Editor *e, const Win *w, const Doc *d, const View *v,
                    size_t r)
{
    ImgGeom g;
    long x, W = win_text_w(w);
    int colors = e->color_depth != COLOR_NONE, last = -1, i;
    Rgb lf = { 0, 0, 0 }, lb = { 0, 0, 0 };

    base_on(o, e, e->theme->bg);
    for (i = 0; i < ngfx_wins; i++)
        if (gfx_wins[i] == w) {
            spaces(o, (size_t)w->w);
            sbuf_adds(o, "\x1b[0m");
            return;
        }
    editor_img_geom(w, d, v, &g);
    W = W > 0 ? W : 0;
    for (x = 0; x < W; x++) {
        Rgb t, b;
        /* the middle of each half of the cell, in screen pixels */
        long X = x * g.cw + g.cw / 2, Y = (long)r * g.ch;
        int ht = editor_img_pixel(e, d, &g, X, Y + g.ch / 4, &t);
        int hb = editor_img_pixel(e, d, &g, X, Y + (3 * g.ch) / 4, &b);

        if (!ht && !hb) {
            if (last != 0) {
                sbuf_adds(o, "\x1b[0m");
                base_on(o, e, e->theme->bg);
                last = 0;
            }
            sbuf_adds(o, " ");
            continue;
        }
        if (!colors) {
            /* no colors: the brightness as a character */
            static const char ramp[] = " .:-=+*#%@";
            Rgb c = ht ? t : b;
            int lum = (c.r * 3 + c.g * 6 + c.b) / 10;

            sbuf_add(o, &ramp[lum * 9 / 255], 1);
            continue;
        }
        if (!ht || !hb) {
            /* half of the cell is past the image: the background there */
            if (last != 0) {
                sbuf_adds(o, "\x1b[0m");
                base_on(o, e, e->theme->bg);
            }
            theme_fg(o, e->color_depth, ht ? t : b);
            sbuf_adds(o, ht ? "\xe2\x96\x80" : "\xe2\x96\x84");
            last = 0;
            continue;
        }
        if (last != 1 || lf.r != t.r || lf.g != t.g || lf.b != t.b)
            theme_fg(o, e->color_depth, t);
        if (last != 1 || lb.r != b.r || lb.g != b.g || lb.b != b.b)
            theme_bg(o, e->color_depth, b);
        lf = t;
        lb = b;
        last = 1;
        sbuf_adds(o, "\xe2\x96\x80");
    }
    spaces(o, (size_t)w->w > (size_t)W ? (size_t)w->w - (size_t)W : 0);
    sbuf_adds(o, "\x1b[0m");
}

enum { HX_SEL = 1, HX_CHG = 2, HX_ZERO = 4, HX_CTRL = 8, HX_TWIN = 16, HX_DIFF = 32 };

/* One cell of a hex row (two digits or a character) with its attributes, then back to the
 * row's own. */
static void hex_cell(SBuf *o, const Editor *e, const char *t, size_t n, int at)
{
    int colors = e->color_depth != COLOR_NONE;

    if (at & HX_SEL)
        sbuf_adds(o, "\x1b[7m");
    if (at & HX_TWIN)
        sbuf_adds(o, "\x1b[4m");
    if (at & HX_DIFF) {
        /* a byte that differs from the other file of a comparison: reversed, the removed color */
        if (colors)
            theme_fg(o, e->color_depth, e->theme->git_del);
        sbuf_adds(o, "\x1b[7m");
    } else if (at & HX_CHG) {
        sbuf_adds(o, "\x1b[1m");
        if (colors)
            theme_fg(o, e->color_depth, e->theme->git_mod);
    } else if (at & HX_ZERO) {
        sbuf_adds(o, "\x1b[2m");
    } else if ((at & HX_CTRL) && colors) {
        theme_fg(o, e->color_depth, e->theme->cls[SC_NUMBER]);
    }
    sbuf_add(o, t, n);
    if (at & (HX_SEL | HX_TWIN | HX_CHG | HX_ZERO | HX_DIFF))
        sbuf_adds(o, "\x1b[22;24;27m");
    if (colors && (at & (HX_CHG | HX_CTRL | HX_DIFF)))
        theme_fg(o, e->color_depth, e->theme->fg);
}

/* Row r of a hex pane: the offset, the bytes in hex, the same as text; exactly w->w cells. */
static void hex_row(SBuf *o, const Editor *e, const Win *w, size_t r, int active)
{
    const Doc *d = w->doc;
    HexBuf *h = d->hex;
    const View *v = &w->view;
    int per = editor_hex_per_row(w), offw = editor_hex_offw(d), i, part;
    size_t tw = (size_t)win_text_w(w), size = hex_size(h), off0 = (v->htop + r) * (size_t)per;
    size_t sa = 0, sb = 0, n, used;
    int colors = e->color_depth != COLOR_NONE;
    unsigned char b[16];
    char t[32];

    if (colors) {
        theme_fg(o, e->color_depth, e->theme->fg);
        if (e->theme->has_bg)
            theme_bg(o, e->color_depth, e->theme->bg);
    }
    spaces(o, (size_t)win_gutter(w));
    if (off0 > size || (off0 == size && off0 > 0 && !(active && v->hoff == size))) {
        sbuf_adds(o, "\x1b[2m~\x1b[22m");
        spaces(o, tw - 1);
        sbuf_adds(o, "\x1b[0m");
        return;
    }
    if (active && v->hsel && v->hanchor != v->hoff) {
        sa = v->hanchor < v->hoff ? v->hanchor : v->hoff;
        sb = v->hanchor < v->hoff ? v->hoff : v->hanchor;
    }
    n = hex_read(h, off0, b, (size_t)per);
    used = (size_t)snprintf(t, sizeof t, "%0*zX", offw, off0);
    sbuf_adds(o, "\x1b[2m");
    sbuf_add(o, t, used);
    sbuf_adds(o, "\x1b[22m  ");
    used += 2;
    for (part = 0; part < 2; part++) {
        if (part == 1) {
            sbuf_adds(o, "|");
            used++;
        }
        for (i = 0; i < per; i++) {
            size_t off = off0 + (size_t)i;
            int at = 0;

            if ((size_t)i >= n) {
                spaces(o, part ? 1 : 3 + (i % 8 == 7 && i + 1 < per));
                used += part ? 1 : 3 + (i % 8 == 7 && i + 1 < per);
                continue;
            }
            if (off >= sa && off < sb)
                at |= HX_SEL;
            if (active && off == v->hoff && part != v->hascii)
                at |= HX_TWIN;
            if (hex_changed(h, off))
                at |= HX_CHG;
            if (editor_hex_differs(e, d, off))
                at |= HX_DIFF;
            if (b[i] == 0)
                at |= HX_ZERO;
            else if (b[i] < 0x20 || b[i] >= 0x7f)
                at |= HX_CTRL;
            if (part) {
                t[0] = b[i] >= 0x20 && b[i] < 0x7f ? (char)b[i] : '.';
                hex_cell(o, e, t, 1, at);
                used++;
                continue;
            }
            snprintf(t, sizeof t, "%02x", b[i]);
            hex_cell(o, e, t, 2, at);
            /* the blank between two selected bytes is selected too */
            if ((at & HX_SEL) && off + 1 < sb && (size_t)i + 1 < n)
                hex_cell(o, e, " ", 1, HX_SEL);
            else
                sbuf_adds(o, " ");
            if (i % 8 == 7 && i + 1 < per)
                sbuf_adds(o, " ");
            used += 3 + (i % 8 == 7 && i + 1 < per);
        }
    }
    sbuf_adds(o, "|");
    used++;
    spaces(o, tw > used ? tw - used : 0);
    sbuf_adds(o, "\x1b[0m");
}

/* A screen row inside the pane area: sidebar, panes and the separators between them. */
static void ted_row(SBuf *o, const Editor *pe, const ThemeEdit *t, int r);

/* pe: the editor with the theme the theme editor started from, for its panel */
static void pane_row(SBuf *o, const Editor *e, Win *const *wins, size_t nwins, int y,
                     const PopupGeom *pg, const Editor *pe)
{
    int x = 0, end = e->cols - (e->ted ? TED_W + 1 : 0);

    if (e->sidebar_w > 0) {
        sidebar_row(o, e, y - e->text_y);
        x = e->sidebar_w;
        if (x < e->cols) {
            separator(o, e);
            x++;
        }
    }
    while (x < end) {
        const Win *w = win_at(wins, nwins, x, y);

        if (!w) {
            separator(o, e);
            x++;
            continue;
        }
        if (y - w->y < w->h - 1) {
            Ovl ov;
            int use = pg->on && w == e->layout.active && y >= pg->row0 && y < pg->row0 + pg->h;
            const RowMap *m = rowmap_of(w);
            size_t r = (size_t)(y - w->y), line;
            const WrapSeg *g = NULL;

            if (m && r < m->n) {
                line = m->y[r];
                if (win_wrap_w(w) > 0 && line < w->doc->buf.nlines)
                    g = &m->g[r];
            } else {
                line = fold_nth(&w->doc->buf, w->view.rowoff, r);
            }
            if (use) {
                size_t k = (size_t)(y - pg->row0);

                ov.c0 = (g ? g->c0 - g->indent : w->view.coloff) + (size_t)pg->cx;
                ov.c1 = ov.c0 + (size_t)pg->w;
                ov.cand = &e->comp.v[e->comp.top + k];
                ov.sel = e->comp.top + k == e->comp.sel;
            }
            if (w == e->layout.active && e->peek)
                img_row(o, e, w, e->peek, &e->peek_view, r);
            else if (w->doc->img)
                img_row(o, e, w, w->doc, &w->view, r);
            else if (w->doc->hex)
                hex_row(o, e, w, r, w == e->layout.active);
            else
                text_row(o, e, w, line, w == e->layout.active, use ? &ov : NULL, g);
        }
        else
            status_row(o, w, w == e->layout.active,
                       w == e->layout.active && e->comp.scanning ? (int)(e->comp.spin & 3) : -1,
                       e);
        x += w->w;
    }
    if (e->ted) {
        separator(o, pe);
        ted_row(o, pe, e->ted, y - e->text_y);
    }
}

/* ---- graphics protocols ------------------------------------------------------------------- */

/* The image panes to draw with the protocol of the terminal: not those a menu or a list
 * covers (half blocks there until it closes). */
static int gfx_slots(const Editor *e, Win *const *wins, size_t nwins, const MenuDrop *md,
                     GfxSlot *s)
{
    int proto = gfx_proto(&e->gfx), n = 0;
    size_t i;

    if (proto == GFX_BLOCKS || e->color_depth == COLOR_NONE)
        return 0;
    for (i = 0; i < nwins && n < GFX_SLOTS; i++) {
        const Win *w = wins[i];
        int peek = w == e->layout.active && e->peek;
        const Doc *d = peek ? e->peek : w->doc;
        const View *v = peek ? &e->peek_view : &w->view;
        int tx = w->x + win_gutter(w), tw = win_text_w(w), th = w->h - 1;
        long px0, px1, py0, py1;
        ImgGeom g;

        if (!d->img || tw < 1 || th < 1)
            continue;
        if (md && md->x < tx + tw && md->x + md->w > tx && md->y < w->y + th &&
            md->y + md->h > w->y)
            continue;
        if (e->picker.on && w->y + th > e->rows - EDITOR_BOTTOM(e) - render_picker_height(e))
            continue;
        editor_img_geom(w, d, v, &g);
        px0 = g.ox > 0 ? g.ox : 0;
        py0 = g.oy > 0 ? g.oy : 0;
        px1 = g.ox + g.dw < g.W ? g.ox + g.dw : g.W;
        py1 = g.oy + g.dh < g.H2 ? g.oy + g.dh : g.H2;
        if (px1 <= px0 || py1 <= py0)
            continue;
        memset(&s[n], 0, sizeof s[n]);
        s[n].d = d;
        s[n].w = w;
        s[n].v = v;
        s[n].px = d->img->im.px;
        s[n].num = g.num;
        s[n].den = g.den;
        s[n].ox = g.ox;
        s[n].oy = g.oy;
        s[n].cw = g.cw;
        s[n].ch = g.ch;
        s[n].cx0 = (int)(px0 / g.cw);
        s[n].cy0 = (int)(py0 / g.ch);
        s[n].cols = (int)((px1 + g.cw - 1) / g.cw) - s[n].cx0;
        s[n].rows = (int)((py1 + g.ch - 1) / g.ch) - s[n].cy0;
        s[n].x = tx + s[n].cx0;
        s[n].y = w->y + s[n].cy0;
        s[n].proto = proto;
        s[n].checker = d->img->checker;
        s[n].has_bg = e->theme->has_bg;
        s[n].bg = e->theme->bg;
        gfx_wins[n] = w;
        n++;
    }
    ngfx_wins = n;
    return n;
}

static int gfx_same(const GfxSlot *a, const GfxSlot *b)
{
    return memcmp(&a->d, &b->d, sizeof *a - offsetof(GfxSlot, d)) == 0;
}

/* The cells of slot s as pixels (those outside the image left as they are) in its protocol. */
static void gfx_draw(SBuf *o, const Editor *e, const GfxSlot *s)
{
    int W = s->cols * s->cw, H = s->rows * s->ch, i, j;
    unsigned char *px = xmalloc((size_t)W * (size_t)H * 4);
    ImgGeom g;

    editor_img_geom(s->w, s->d, s->v, &g);
    for (j = 0; j < H; j++)
        for (i = 0; i < W; i++) {
            unsigned char *p = px + ((size_t)j * (size_t)W + (size_t)i) * 4;
            Rgb c;

            if (editor_img_pixel(e, s->d, &g, (long)s->cx0 * s->cw + i,
                                 (long)s->cy0 * s->ch + j, &c)) {
                p[0] = c.r;
                p[1] = c.g;
                p[2] = c.b;
                p[3] = 255;
            } else {
                p[0] = p[1] = p[2] = p[3] = 0;
            }
        }
    sbuf_addf(o, "\x1b[%d;%dH", s->y + 1, s->x + 1);
    if (s->proto == GFX_KITTY) {
        sbuf_addf(o, "\x1b_Ga=d,d=I,i=%d,q=2\x1b\\", s->id);
        gfx_kitty(o, px, W, H, s->id, s->cols, s->rows);
    } else if (s->proto == GFX_SIXEL) {
        gfx_sixel(o, px, W, H);
    } else {
        gfx_iterm(o, px, W, H, s->cols, s->rows);
    }
    free(px);
}

/* ---- the theme editor ----------------------------------------------------------------------- */

/* Whether the colour of entry i is a background (the sample shows it so) or a text colour. */
static int ted_is_back(size_t i)
{
    const char *k = theme_key(i)->key;

    return strcmp(k, "background") == 0 || strcmp(k, "match") == 0 || strcmp(k, "popup") == 0 ||
           strcmp(k, "popup_sel") == 0;
}

/* Row r of the theme editor's panel, drawn with the theme it started from (pe): the colours
 * shown in it, the swatches and the sample, are those of the theme being changed. */
static void ted_row(SBuf *o, const Editor *pe, const ThemeEdit *t, int r)
{
    int u = pe->glyphs != GLYPHS_ASCII, pal = t->mode == TED_PALETTE;
    size_t used = 0, W = TED_W, i;
    char buf[200];
    TedGeom g;

    ted_layout(pe, &g);
    if (r == 0) {
        bar(o, pe, BAR_ON);
        snprintf(buf, sizeof buf, " %s: %s", tr("Theme"), t->name);
        used = fit_cols(o, buf, strlen(buf), W);
    } else if (r <= g.listh) {
        i = g.one ? t->sel : t->top + (size_t)(r - 1);
        row_on(o, pe, i == t->sel);
        if (i < theme_nkeys()) {
            const Rgb *c = theme_slot((Theme *)&t->work, i);
            int none = i == 1 && !t->work.has_bg;
            const char *lab = tr(theme_key(i)->label);
            size_t lw = W - 15;

            sbuf_adds(o, " ");
            sbuf_adds(o, ted_changed(t, i) ? (u ? "\xe2\x80\xa2" : "*") : " ");
            sbuf_adds(o, " ");
            used = 3 + fit_cols(o, lab, strlen(lab), lw);
            spaces(o, 3 + lw - used);
            sbuf_adds(o, " ");
            if (none || pe->color_depth == COLOR_NONE) {
                sbuf_adds(o, "--");
            } else {
                theme_bg(o, pe->color_depth, *c);
                sbuf_adds(o, "  ");
                row_on(o, pe, i == t->sel);
            }
            snprintf(buf, sizeof buf, " %-7s ", none ? "none" : "");
            if (!none)
                snprintf(buf, sizeof buf, " #%02x%02x%02x ", c->r, c->g, c->b);
            sbuf_adds(o, buf);
            used = W;
        }
    } else if (r == g.listh + 1) {
        base_on(o, pe, pe->theme->bg);
        for (used = 0; used < W; used++)
            sbuf_adds(o, u ? "\xe2\x94\x80" : "-");
    } else if (g.pal_rows && r >= g.pal_y && r < g.pal_y + g.pal_rows) {
        /* a row of the palette: the cell chosen marked [], the colour of the entry with a dot */
        Rgb cur = pal ? t->pal_before : *theme_slot((Theme *)&t->work, t->sel);
        size_t k0 = (size_t)(r - g.pal_y) * TED_PAL_COLS, k;

        base_on(o, pe, pe->theme->bg);
        sbuf_adds(o, " ");
        used = 1;
        for (k = k0; k < k0 + TED_PAL_COLS; k++) {
            Rgb c = t->pal[k];
            const char *mark = "  ";

            if (!t->pal_ok[k]) {
                sbuf_adds(o, "   ");
                used += 3;
                continue;
            }
            if (pal && k == t->psel)
                mark = "[]";
            else if (c.r == cur.r && c.g == cur.g && c.b == cur.b)
                mark = u ? " \xe2\x80\xa2" : " *";
            theme_bg(o, pe->color_depth, c);
            if (strcmp(mark, "  ") != 0) {
                Rgb ink;
                int lum = (c.r * 299 + c.g * 587 + c.b * 114) / 1000;

                ink.r = ink.g = ink.b = (unsigned char)(lum > 128 ? 0 : 255);
                theme_fg(o, pe->color_depth, ink);
            }
            sbuf_adds(o, mark);
            sbuf_adds(o, "\x1b[0m");
            base_on(o, pe, pe->theme->bg);
            sbuf_adds(o, " ");
            used += 3;
        }
    } else if (r == g.hsl_y && pal) {
        Rgb c = t->pal[t->psel];

        base_on(o, pe, pe->theme->bg);
        snprintf(buf, sizeof buf, " #%02x%02x%02x", c.r, c.g, c.b);
        used = fit_cols(o, buf, strlen(buf), W);
    } else if (r == g.hsl_y) {
        static const char *const nm[3] = { N_("H"), N_("S"), N_("L") };
        int v[3], k;

        v[0] = (t->h + 5) / 10;
        v[1] = (t->s + 5) / 10;
        v[2] = (t->l + 5) / 10;
        base_on(o, pe, pe->theme->bg);
        for (k = 0; k < 3; k++) {
            size_t cw = k < 2 ? W / 3 : W - 2 * (W / 3), n;

            if (k == t->chan)
                bar(o, pe, BAR_ON);
            snprintf(buf, sizeof buf, " %s %d%s", tr(nm[k]), v[k], k == 0 ? (u ? "\xc2\xb0" : "")
                                                                          : "%");
            n = fit_cols(o, buf, strlen(buf), cw);
            spaces(o, cw - n);
            if (k == t->chan) {
                sbuf_adds(o, "\x1b[0m");
                base_on(o, pe, pe->theme->bg);
            }
        }
        used = W;
    } else if (r == g.hsl_y + 1) {
        const Rgb *c = theme_slot((Theme *)&t->work, t->sel);
        const char *s = tr("Sample text");

        base_on(o, pe, pe->theme->bg);
        sbuf_adds(o, " ");
        if (pe->color_depth != COLOR_NONE) {
            if (ted_is_back(t->sel)) {
                theme_bg(o, pe->color_depth, t->sel == 1 && !t->work.has_bg ? pe->theme->bg : *c);
                theme_fg(o, pe->color_depth, t->work.fg);
            } else {
                theme_bg(o, pe->color_depth, t->work.has_bg ? t->work.bg : pe->theme->bg);
                theme_fg(o, pe->color_depth, *c);
            }
        }
        snprintf(buf, sizeof buf, " %s ", s);
        used = 1 + fit_cols(o, buf, strlen(buf), W - 2);
        sbuf_adds(o, "\x1b[0m");
        base_on(o, pe, pe->theme->bg);
    } else if (r == g.hsl_y + 2) {
        const char *s = t->sel == 1 && !pal ? tr("Space: the terminal's background") : "";

        base_on(o, pe, pe->theme->bg);
        sbuf_adds(o, " ");
        used = 1 + fit_cols(o, s, strlen(s), W - 1);
    } else {
        base_on(o, pe, pe->theme->bg);
    }
    spaces(o, used < W ? W - used : 0);
    sbuf_adds(o, "\x1b[0m");
}

/* ---- the menu bar ------------------------------------------------------------------ */

/* The menu bar has its colours with any theme, also one with the terminal's background (dark):
 * reverse video with faint (SGR 2), as the other bars have there, is shown by PuTTY as italic. */
static void mbar(SBuf *o, const Editor *e, int mode)
{
    if (e->color_depth != COLOR_NONE)
        bar_rgb(o, e, mode);
    else
        bar(o, e, mode);
}

/* Greyed text on the colours just set: a dimmer foreground. */
static void grey(SBuf *o, const Editor *e, Rgb fg, Rgb bg)
{
    if (e->color_depth != COLOR_NONE)
        theme_fg(o, e->color_depth, mix_rgb(fg, bg, 45));
    else
        sbuf_adds(o, "\x1b[2m");
}

static void menubar_row(SBuf *o, const Editor *e)
{
    const Theme *t = e->theme;
    Rgb dim = mix_rgb(t->fg, t->bg, 55);
    MenuBar b;
    int i, x = 1;

    menu_bar_layout(e, &b);
    mbar(o, e, BAR_DIM);
    sbuf_adds(o, " ");
    for (i = 0; i < b.n; i++) {
        const char *s = menu_title(b.menu[i]);

        spaces(o, (size_t)(b.x0[i] - x));
        if (b.menu[i] == e->menu.open)
            mbar(o, e, BAR_LIFT);
        sbuf_adds(o, " ");
        sbuf_adds(o, s);
        sbuf_adds(o, " ");
        if (b.menu[i] == e->menu.open)
            mbar(o, e, BAR_DIM);
        x = b.x1[i];
    }
    for (i = 0; i < b.nb; i++) {
        int on = menu_enabled(e, b.cmd[i]);
        int hot = on && b.cmd[i] >= 0 && strcmp(commands[b.cmd[i]].id, "save") == 0 &&
                  e->doc->buf.modified;

        spaces(o, (size_t)(b.bx0[i] - x));
        if (hot)
            mbar(o, e, BAR_LIFT);        /* unsaved changes: Save stands out */
        else if (!on)
            grey(o, e, t->bg, dim);
        sbuf_adds(o, " ");
        sbuf_adds(o, b.label[i]);
        sbuf_adds(o, " ");
        if (hot || !on)
            mbar(o, e, BAR_DIM);
        x = b.bx1[i];
    }
    spaces(o, (size_t)(e->cols > x ? e->cols - x : 0));
    sbuf_adds(o, "\x1b[0m");
}

/* The background of the menu's list: the popup grey moved towards the text colour, so that it
 * differs from the text area, from the file browser (the popup grey) and from the chosen row.
 * Also for a theme with no background of its own, which has the terminal's under the text. */
static Rgb menu_bg(const Editor *e)
{
    return mix_rgb(e->theme->fg, e->theme->popup, 22);
}

/* Greyed text in the list, which has its colours with any theme. */
static void menu_grey(SBuf *o, const Editor *e, int sel)
{
    if (e->color_depth != COLOR_NONE)
        theme_fg(o, e->color_depth, mix_rgb(e->theme->fg, sel ? e->theme->popup_sel : menu_bg(e),
                                            45));
    else
        sbuf_adds(o, "\x1b[2m");
}

static void menu_on(SBuf *o, const Editor *e, int sel)
{
    if (e->color_depth == COLOR_NONE) {
        sbuf_adds(o, sel ? "\x1b[1m" : "\x1b[7m");
        return;
    }
    theme_bg(o, e->color_depth, sel ? e->theme->popup_sel : menu_bg(e));
    theme_fg(o, e->color_depth, e->theme->fg);
}

/* Row r of the open menu's list, drawn over what is under it. */
static void menu_drop_row(SBuf *o, const Editor *e, const MenuDrop *d, int r)
{
    const Theme *t = e->theme;
    int i = e->menu.top + r, sel = i == e->menu.sel, used = 0, on;
    int u = e->glyphs != GLYPHS_ASCII;
    char name[160], key[160], val[64];

    sbuf_addf(o, "\x1b[%d;%dH\x1b[0m", d->y + r + 1, d->x + 1);
    menu_on(o, e, sel);
    if (i >= d->n) {
        spaces(o, (size_t)d->w);
    } else if (d->cmd[i] < 0) {
        menu_grey(o, e, 0);
        for (used = 0; used < d->w; used++)
            sbuf_adds(o, u ? "\xe2\x94\x80" : "-");
    } else {
        on = menu_enabled(e, d->cmd[i]);
        if (!on)
            menu_grey(o, e, sel);
        sbuf_adds(o, " ");
        if (command_state(e, d->cmd[i], val, sizeof val) == 1)
            sbuf_adds(o, e->glyphs == GLYPHS_UNICODE ? "\xe2\x9c\x93" : u ? "\xe2\x88\x9a" : "*");
        else
            sbuf_adds(o, " ");
        sbuf_adds(o, " ");
        used = 3;
        menu_item_name(e, d->cmd[i], name, sizeof name);
        used += (int)fit_cols(o, name, strlen(name), (size_t)(d->w - used - 1));
        menu_item_keys(e, d, d->cmd[i], key, sizeof key);
        if (key[0]) {
            int kw;

            kw = (int)utf8_cols(key, strlen(key), strlen(key), 8);
            if (used + 3 + kw < d->w) {
                spaces(o, (size_t)(d->w - 1 - kw - used));
                if (on && !sel && e->color_depth != COLOR_NONE)
                    theme_fg(o, e->color_depth, mix_rgb(t->fg, menu_bg(e), 65));
                sbuf_adds(o, key);
                used = d->w - 1;
            }
        }
        spaces(o, (size_t)(d->w > used ? d->w - used : 0));
    }
    /* more items above or below: an arrow in the last column */
    if ((r == 0 && e->menu.top > 0) || (r == d->h - 1 && e->menu.top + d->h < d->n)) {
        sbuf_addf(o, "\x1b[%d;%dH", d->y + r + 1, d->x + d->w);
        sbuf_adds(o, r == 0 ? (u ? "\xe2\x96\xb2" : "^") : (u ? "\xe2\x96\xbc" : "v"));
    }
    sbuf_adds(o, "\x1b[0m");
}

void render_frame(Render *r, const Editor *e)
{
    int y, changed = 0, cr, cc, pcol, drop, hide = 0, ngs, i, k, redraw[GFX_SLOTS];
    int cleared = r->need_clear;
    GfxSlot gs[GFX_SLOTS];
    char *rew;
    PopupGeom pg;
    MenuDrop md;
    Win *wins[64];
    size_t nwins;
    const Win *aw = e->layout.active;
    static Editor ped;
    const Editor *pe = e;

    if (e->rows < 3 || e->cols < 1)
        return;
    if (e->ted) {
        /* the panel of the theme editor keeps the theme it started from */
        ped = *e;
        ped.theme = &e->ted->orig;
        pe = &ped;
    }
    if (e->rows != r->nrows || e->cols != r->ncols) {
        drop_rows(r);
        r->prev = xmalloc((size_t)e->rows * sizeof *r->prev);
        r->prevlen = xmalloc((size_t)e->rows * sizeof *r->prevlen);
        memset(r->prev, 0, (size_t)e->rows * sizeof *r->prev);
        memset(r->prevlen, 0, (size_t)e->rows * sizeof *r->prevlen);
        r->nrows = e->rows;
        r->ncols = e->cols;
        r->need_clear = 1;
        r->cur_r = r->cur_c = 0;
    }
    nwins = layout_wins(&e->layout, wins, 64);
    if (nwins > 64)
        nwins = 64;
    nenc = 0;

    r->frame.len = 0;
    /* the cursor is drawn by the terminal in its own colour, which may be the colour of a light
     * theme's background: set it to the text colour of the theme (OSC 12), reset on exit */
    if (r->cur_theme != e->theme || r->cur_depth != e->color_depth ||
        r->cur_fg.r != e->theme->fg.r || r->cur_fg.g != e->theme->fg.g ||
        r->cur_fg.b != e->theme->fg.b) {
        if (themed(e))
            sbuf_addf(&r->frame, "\x1b]12;#%02x%02x%02x\x07", e->theme->fg.r, e->theme->fg.g,
                      e->theme->fg.b);
        else
            sbuf_adds(&r->frame, "\x1b]112\x07");
        r->cur_theme = e->theme;
        r->cur_fg = e->theme->fg;
        r->cur_depth = e->color_depth;
    }
    if (r->need_clear) {
        sbuf_adds(&r->frame, "\x1b[?25l\x1b[2J");
        changed = 1;
        r->need_clear = 0;
    }

    rowmaps_build(wins, nwins);
    popup_geom(e, &pg);
    drop = menu_drop_layout(e, &md);
    /* the images of the graphics protocol: those gone or changed are taken away (kitty's
     * deleted, the rows of the others written again), the new ones drawn after the rows */
    ngs = gfx_slots(e, wins, nwins, drop ? &md : NULL, gs);
    rew = xmalloc((size_t)e->rows);
    memset(rew, 0, (size_t)e->rows);
    for (i = 0; i < ngs; i++)
        redraw[i] = 1;
    for (k = 0; k < r->ngs; k++) {
        const GfxSlot *old = &r->gs[k];

        for (i = 0; i < ngs; i++)
            if (redraw[i] && gfx_same(old, &gs[i]))
                break;
        if (i < ngs && !cleared) {
            gs[i].id = old->id;
            redraw[i] = 0;
            continue;
        }
        if (old->proto == GFX_KITTY) {
            sbuf_addf(&r->frame, "\x1b_Ga=d,d=I,i=%d,q=2\x1b\\", old->id);
        } else {
            for (y = old->y; y < old->y + old->rows && y < r->nrows; y++) {
                free(r->prev[y]);
                r->prev[y] = NULL;
            }
        }
    }
    for (i = 0; i < ngs; i++)
        if (!gs[i].id) {
            /* kitty's id: the first not taken */
            for (gs[i].id = 1;; gs[i].id++) {
                for (k = 0; k < ngs && (k == i || gs[k].id != gs[i].id); k++)
                    ;
                if (k == ngs)
                    break;
            }
        }
    pcol = -1;
    nhits = 0;
    for (y = 0; y < e->rows; y++) {
        SBuf *row = &r->row;
        int bottom = e->rows - EDITOR_BOTTOM(e);

        row->len = 0;
        if (y == e->rows - 1) {
            base_on(row, e, e->theme->bg);
            message_row(row, e, &pcol);
            base_off(row, e);
        } else if (y == e->rows - 2 && e->keybar == KEYBAR_LINE) {
            base_on(row, e, e->theme->bg);
            keybar_row(row, e);
            base_off(row, e);
        } else if (e->picker.on && y >= bottom - render_picker_height(e))
            picker_row(row, e, y - (bottom - render_picker_height(e)));
        else if (y == e->menu_y)
            menubar_row(row, e);
        else if (y == e->tab_y)
            tab_row(row, e);
        else
            pane_row(row, e, wins, nwins, y, &pg, pe);
        if (drop && y >= md.y && y < md.y + md.h)
            menu_drop_row(row, e, &md, y - md.y);

        if (r->prev[y] && r->prevlen[y] == row->len &&
            memcmp(r->prev[y], row->p, row->len) == 0)
            continue;
        if (!changed) {
            sbuf_adds(&r->frame, "\x1b[?25l");
            changed = 1;
        }
        sbuf_addf(&r->frame, "\x1b[%d;1H", y + 1);
        sbuf_add(&r->frame, row->p, row->len);
        rew[y] = 1;
        r->prev[y] = xrealloc(r->prev[y], row->len);
        memcpy(r->prev[y], row->p, row->len);
        r->prevlen[y] = row->len;
    }
    rowmaps_free();
    for (i = 0; i < ngs; i++) {
        /* text written over a Sixel or iTerm2 image takes it away */
        for (y = gs[i].y; !redraw[i] && gs[i].proto != GFX_KITTY && y < gs[i].y + gs[i].rows &&
             y < e->rows; y++)
            redraw[i] = rew[y];
        if (!redraw[i])
            continue;
        if (!changed) {
            sbuf_adds(&r->frame, "\x1b[?25l");
            changed = 1;
        }
        gfx_draw(&r->frame, e, &gs[i]);
    }
    memcpy(r->gs, gs, sizeof gs);
    r->ngs = ngs;
    ngfx_wins = 0;
    free(rew);

    if (drop) {
        cr = md.y + (e->menu.sel >= e->menu.top ? e->menu.sel - e->menu.top : 0) + 1;
        cc = md.x + 1;
    } else if (e->picker.on) {
        cr = e->rows - EDITOR_BOTTOM(e) + 1 - render_picker_height(e);
        cc = 1 + 1 + (int)utf8_cols(e->picker.title, strlen(e->picker.title),
                                     strlen(e->picker.title), 8) + 3 +
             (int)utf8_cols(e->picker.query, e->picker.qlen,
                            e->picker.qlen - (e->picker.qback < e->picker.qlen ?
                                              e->picker.qback : e->picker.qlen), 8);
        if (cc > e->cols)
            cc = e->cols;
    } else if (e->prompt_on && pcol >= 0) {
        cr = e->rows;
        cc = pcol + 1;
    } else if (e->ted) {
        TedGeom g;

        ted_layout(e, &g);
        if (e->ted->mode == TED_PALETTE) {
            cr = g.y0 + g.pal_y + (int)(e->ted->psel / TED_PAL_COLS) + 1;
            cc = g.x0 + TED_PAL_X((int)(e->ted->psel % TED_PAL_COLS)) + 1;
        } else {
            cr = g.y0 + 2 + (g.one ? 0 : (int)(e->ted->sel - e->ted->top));
            cc = g.x0 + 2;
        }
    } else if (aw->doc->img || (e->peek && !(e->sidebar_on && e->sidebar_focus))) {
        hide = 1;                           /* nothing to point at in an image */
        cr = aw->y + 1;
        cc = aw->x + 1;
    } else if (aw->doc->hex) {
        const View *v = &aw->view;
        size_t per = (size_t)editor_hex_per_row(aw);

        cr = aw->y + (int)(v->hoff / per - (v->hoff / per >= v->htop ? v->htop : 0)) + 1;
        cc = aw->x + win_gutter(aw) + editor_hex_x(aw, (int)(v->hoff % per), v->hascii) +
             (v->hascii ? 0 : v->hlow) + 1;
    } else {
        size_t row = 0, col = 0;

        editor_screen_at(aw, &aw->view, e->cy, e->cx, &row, &col);
        cr = aw->y + (int)row + 1;
        cc = aw->x + win_gutter(aw) + (int)col + 1;
    }
    if (changed || cr != r->cur_r || cc != r->cur_c) {
        sbuf_addf(&r->frame, "\x1b[%d;%dH", cr, cc);
        r->cur_r = cr;
        r->cur_c = cc;
    }
    /* overwrite mode: an underlined cursor (the terminal's own in insert mode) */
    {
        int ovr = aw->doc->hex ? !aw->doc->hex->ins : e->overwrite;

        if (r->cur_shape != ovr) {
            sbuf_adds(&r->frame, ovr ? "\x1b[4 q" : "\x1b[0 q");
            r->cur_shape = ovr;
        }
    }
    if (hide && (changed || !r->cur_hidden)) {
        sbuf_adds(&r->frame, "\x1b[?25l");
    } else if (!hide && (changed || r->cur_hidden)) {
        sbuf_adds(&r->frame, "\x1b[?25h");
    }
    r->cur_hidden = hide;
    if (r->frame.len > 0)
        term_write(r->frame.p, r->frame.len);
}
