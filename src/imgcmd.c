/* The image view: a document with Doc.img, drawn by img_row in render.c with half blocks. */
#include "sys.h"
#include "commands.h"
#include "editor.h"
#include "image.h"
#include "i18n.h"
#include "term.h"
#include "util.h"

#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

/* The zoom levels of + and -, in thousandths. */
static const int levels[] = {
    10, 20, 25, 33, 50, 67, 100, 125, 167, 250, 333, 500, 667, 1000, 1500, 2000, 3000, 4000,
    6000, 8000, 12000, 16000
};
#define NLEVELS ((int)(sizeof levels / sizeof levels[0]))

static long gcd(long a, long b)
{
    while (b) {
        long t = a % b;

        a = b;
        b = t;
    }
    return a ? a : 1;
}

/* ---- geometry ----------------------------------------------------------------------------- */

/* The screen pixels of a cell: a column and two half rows with half blocks, the real pixels
 * with a graphics protocol. */
static int unit_w = 1, unit_h = 2;

int editor_img_units(int cw, int ch)
{
    int changed = cw != unit_w || ch != unit_h;

    unit_w = cw > 0 ? cw : 1;
    unit_h = ch > 0 ? ch : 2;
    return changed;
}

void editor_img_geom(const Win *w, const Doc *d, const View *v, ImgGeom *g)
{
    const Image *im = &d->img->im;
    long W = (long)win_text_w(w) * unit_w, H2 = (long)unit_h * (w->h > 1 ? w->h - 1 : 1), k;

    g->cw = unit_w;
    g->ch = unit_h;
    g->W = W > 0 ? W : 1;
    g->H2 = H2;
    if (v->izoom > 0) {
        g->num = v->izoom;
        g->den = 1000;
    } else if ((long long)g->W * im->h <= (long long)H2 * im->w) {
        g->num = g->W;                      /* as wide as the pane */
        g->den = im->w;
    } else {
        g->num = H2;
        g->den = im->h;
    }
    k = gcd(g->num, g->den);
    g->num /= k;
    g->den /= k;
    if (g->num < g->den) {
        /* as image_shrink makes it */
        g->dw = ((long)im->w * g->num + g->den / 2) / g->den;
        g->dh = ((long)im->h * g->num + g->den / 2) / g->den;
        g->dw = g->dw < 1 ? 1 : g->dw;
        g->dh = g->dh < 1 ? 1 : g->dh;
    } else {
        g->dw = (long)((long long)im->w * g->num / g->den);
        g->dh = (long)((long long)im->h * g->num / g->den);
    }
    g->ox = g->dw <= g->W ? (g->W - g->dw) / 2 : -v->ix;
    g->oy = g->dh <= g->H2 ? (g->H2 - g->dh) / 2 : -v->iy;
}

/* What is under a transparent pixel: the squares of the checkerboard, or the theme's
 * background. */
static Rgb backdrop(const Editor *e, const ImgDoc *gd, long x, long y)
{
    Rgb b = e->theme->bg;
    int dark = (b.r * 3 + b.g * 6 + b.b) / 10 < 128 || !e->theme->has_bg;

    if (gd->checker) {
        long sq = 8L * unit_w;              /* as many cells as with half blocks */
        unsigned char v = ((x / sq + y / sq) & 1) ? (dark ? 0x5a : 0xff) : (dark ? 0x3c : 0xcc);

        b.r = b.g = b.b = v;
    } else if (!e->theme->has_bg) {
        b.r = b.g = b.b = 0;
    }
    return b;
}

int editor_img_pixel(const Editor *e, const Doc *d, const ImgGeom *g, long X, long Y, Rgb *c)
{
    const ImgDoc *gd = d->img;
    long x = X - g->ox, y = Y - g->oy;
    const unsigned char *p;

    if (x < 0 || y < 0 || x >= g->dw || y >= g->dh)
        return 0;
    if (g->num < g->den && gd->sc && gd->snum == g->num && gd->sden == g->den &&
        x < gd->sw && y < gd->sh) {
        p = gd->sc + ((size_t)y * (size_t)gd->sw + (size_t)x) * 4;
    } else {
        long sx = (long)((long long)x * g->den / g->num);
        long sy = (long)((long long)y * g->den / g->num);

        sx = sx < gd->im.w ? sx : gd->im.w - 1;
        sy = sy < gd->im.h ? sy : gd->im.h - 1;
        p = gd->im.px + ((size_t)sy * (size_t)gd->im.w + (size_t)sx) * 4;
    }
    if (p[3] == 255) {
        c->r = p[0];
        c->g = p[1];
        c->b = p[2];
    } else {
        Rgb b = backdrop(e, gd, x, y);
        unsigned a = p[3];

        c->r = (unsigned char)((p[0] * a + b.r * (255 - a)) / 255);
        c->g = (unsigned char)((p[1] * a + b.g * (255 - a)) / 255);
        c->b = (unsigned char)((p[2] * a + b.b * (255 - a)) / 255);
    }
    return 1;
}

static void clamp_scroll(const ImgGeom *g, View *v)
{
    if (g->dw <= g->W || v->ix < 0)
        v->ix = 0;
    else if (v->ix > g->dw - g->W)
        v->ix = g->dw - g->W;
    if (g->dh <= g->H2 || v->iy < 0)
        v->iy = 0;
    else if (v->iy > g->dh - g->H2)
        v->iy = g->dh - g->H2;
}

void editor_img_prepare(const Win *w, Doc *d, View *v)
{
    ImgDoc *gd = d->img;
    ImgGeom g;

    editor_img_geom(w, d, v, &g);
    if (g.num < g.den && (!gd->sc || gd->snum != g.num || gd->sden != g.den)) {
        free(gd->sc);
        gd->sc = image_shrink(&gd->im, (int)g.num, (int)g.den, &gd->sw, &gd->sh);
        gd->snum = (int)g.num;
        gd->sden = (int)g.den;
    }
    clamp_scroll(&g, v);
}

void editor_img_status(const Win *w, const Doc *d, const View *v, char *out, size_t n)
{
    const ImgDoc *gd = d->img;
    ImgGeom g;
    char size[32], zoom[48];
    long pm;

    editor_img_geom(w, d, v, &g);
    if (gd->fsize >= 10 << 20)
        snprintf(size, sizeof size, "%lld MB", gd->fsize >> 20);
    else if (gd->fsize >= 10 << 10)
        snprintf(size, sizeof size, "%lld KB", gd->fsize >> 10);
    else
        snprintf(size, sizeof size, "%lld B", gd->fsize);
    pm = (long)((long long)g.num * 1000 / g.den);
    if (pm >= 10)
        snprintf(zoom, sizeof zoom, "%ld%%", (pm + 5) / 10);
    else
        snprintf(zoom, sizeof zoom, "%ld.%ld%%", pm / 10, pm % 10);
    if (v->izoom == 0) {
        size_t l = strlen(zoom);

        snprintf(zoom + l, sizeof zoom - l, " (%s)", tr("fit"));
    }
    snprintf(out, n, " %s  %d\xc3\x97%d  %s  %s ", image_format_name(gd->im.fmt), gd->im.w,
             gd->im.h, size, zoom);
}

/* ---- commands ----------------------------------------------------------------------------- */

static const char *const img_ids[] = {
    "save_all", "new_file", "open", "quick_open", "recent_files", "recover_files", "quit",
    "buffers", "close_buffer", "next_buffer", "prev_buffer", "split_v", "split_h", "resize_mode",
    "equalize_wins", "close_win", "next_win", "prev_win", "toggle_tree", "find_files", "run",
    "run_again", "run_stop", "next_error", "prev_error", "ai_stop", "ai_model", "help", "about",
    "palette", "menu", "redraw", "hex", "hex_compare", "toggle_mouse", "toggle_menubar",
    "toggle_recover", "toggle_clipboard", "theme", "theme_edit", "colors", "glyphs", "keybar",
    "images", "language", "keyboard_shortcuts"
};

int editor_img_cmd_on(int idx)
{
    size_t i;

    if (idx < 0 || (size_t)idx >= ncommands)
        return 0;
    for (i = 0; i < sizeof img_ids / sizeof img_ids[0]; i++)
        if (strcmp(commands[idx].id, img_ids[i]) == 0)
            return 1;
    return 0;
}

static View *iview(Editor *e)
{
    return &e->layout.active->view;
}

static void zoom_to(Editor *e, int z)
{
    Win *w = e->layout.active;
    View *v = iview(e);
    ImgGeom a, b;
    long long cx, cy;

    editor_img_geom(w, e->doc, v, &a);
    /* the point in the middle of the pane stays there */
    cx = a.W / 2 - a.ox;
    cy = a.H2 / 2 - a.oy;
    v->izoom = z;
    editor_img_geom(w, e->doc, v, &b);
    if (z == 0) {
        v->ix = v->iy = 0;
        return;
    }
    v->ix = (long)(cx * b.num * a.den / ((long long)b.den * a.num) - b.W / 2);
    v->iy = (long)(cy * b.num * a.den / ((long long)b.den * a.num) - b.H2 / 2);
    clamp_scroll(&b, v);
}

static void zoom_step(Editor *e, int in)
{
    ImgGeom g;
    long cur;
    int i, z = -1;

    editor_img_geom(e->layout.active, e->doc, iview(e), &g);
    cur = (long)((long long)g.num * 1000 / g.den);
    if (in) {
        for (i = 0; i < NLEVELS && z < 0; i++)
            if (levels[i] > cur)
                z = levels[i];
    } else {
        for (i = NLEVELS - 1; i >= 0 && z < 0; i--)
            if (levels[i] < cur && ((long)e->doc->img->im.w * levels[i] >= 1000 ||
                                    (long)e->doc->img->im.h * levels[i] >= 1000))
                z = levels[i];
    }
    if (z < 0) {
        editor_set_msg(e, MSG_TTL_MS, "%s", in ? tr("The largest zoom") : tr("The smallest zoom"));
        return;
    }
    zoom_to(e, z);
}

static void scroll_by(Editor *e, long dx, long dy)
{
    Win *w = e->layout.active;
    View *v = iview(e);
    ImgGeom g;

    v->ix += dx;
    v->iy += dy;
    editor_img_geom(w, e->doc, v, &g);
    clamp_scroll(&g, v);
}

static int name_cmp(const void *a, const void *b)
{
    return strcmp(*(char *const *)a, *(char *const *)b);
}

/* The image before or after the shown one in its folder (by name), in its place. */
static void neighbour(Editor *e, int dir)
{
    Doc *d = e->doc;
    const char *path = d->buf.path, *slash = strrchr(path, '/');
    char *folder = slash ? xstrndup(path, slash > path ? (size_t)(slash - path) : 1)
                         : xstrdup(".");
    const char *base = slash ? slash + 1 : path;
    char **v = NULL, err[256];
    size_t n = 0, cap = 0, i;
    long at, k;
    DIR *dp = opendir(folder);
    struct dirent *de;

    while (dp && (de = readdir(dp)) != NULL) {
        if (!image_name_like(de->d_name) && strcmp(de->d_name, base) != 0)
            continue;
        if (n == cap) {
            cap = cap ? cap * 2 : 32;
            v = xrealloc(v, cap * sizeof *v);
        }
        v[n++] = xstrdup(de->d_name);
    }
    if (dp)
        closedir(dp);
    qsort(v, n, sizeof *v, name_cmp);
    for (at = 0; at < (long)n && strcmp(v[at], base) != 0; at++)
        ;
    for (k = at + dir; k >= 0 && k < (long)n; k += dir) {
        char full[4096];
        struct stat st;
        Doc *nd;
        View nv;

        snprintf(full, sizeof full, "%s/%s", folder, v[k]);
        if (stat(full, &st) != 0 || !S_ISREG(st.st_mode))
            continue;
        for (i = 0; i < e->ndocs; i++)
            if (e->docs[i]->buf.path && strcmp(e->docs[i]->buf.path, full) == 0)
                break;
        if (i < e->ndocs) {
            editor_activate(e, e->docs[i]);
            nd = e->docs[i];
        } else {
            nd = doc_new();
            if (doc_load_image(nd, full, err, sizeof err) < 0) {
                doc_free(nd);
                continue;                   /* not one xted can show: the next one */
            }
            nd->img->checker = d->img->checker;
            editor_doc_ready(e, nd);
            memset(&nv, 0, sizeof nv);
            editor_swap_doc(e, d, nd, &nv);
        }
        editor_set_msg(e, MSG_TTL_MS, "%s (%ld / %zu)", v[k], k + 1, n);
        break;
    }
    if (k < 0 || k >= (long)n)
        editor_set_msg(e, MSG_TTL_MS, "%s", dir > 0 ? tr("No more images after this one")
                                                    : tr("No more images before this one"));
    for (i = 0; i < n; i++)
        free(v[i]);
    free(v);
    free(folder);
}

int editor_img_key(Editor *e, Key k)
{
    Win *w = e->layout.active;
    ImgGeom g;
    int cmd = k.code == KEY_CMD ? (k.mods >= 0 && (size_t)k.mods < ncommands ? k.mods : -1)
                                : keymap_find(&e->km, k);
    long sx, sy;

    if (k.code == KEY_NONE)
        return 0;
    editor_img_geom(w, e->doc, iview(e), &g);
    sx = g.W / 8 > 0 ? g.W / 8 : 1;
    sy = g.H2 / 8 > 0 ? g.H2 / 8 : 1;
    /* the keys of the view first: Home, End and Tab are commands of the text elsewhere */
    if (k.code != KEY_CMD && !(k.mods & (MOD_CTRL | MOD_ALT))) {
        switch (k.code) {
        case '+': case '=': case '-': case '_': case '0': case '1': case KEY_LEFT: case KEY_RIGHT:
        case KEY_UP: case KEY_DOWN: case KEY_HOME: case KEY_END: case KEY_PGUP: case KEY_PGDN:
        case KEY_TAB:
            cmd = -1;
            break;
        default:
            break;
        }
    }
    if (cmd >= 0) {
        if (editor_img_cmd_on(cmd))
            return 0;                       /* as everywhere, by handle_key_now */
        editor_set_err(e, MSG_TTL_MS, tr("%s: not available in the image view"),
                       tr(commands[cmd].name));
        return 1;
    }
    if (k.mods & (MOD_CTRL | MOD_ALT))
        return 1;
    switch (k.code) {
    case '+': case '=': zoom_step(e, 1); break;
    case '-': case '_': zoom_step(e, 0); break;
    case '0': zoom_to(e, 0); break;
    case '1': zoom_to(e, 1000); break;
    case KEY_LEFT: scroll_by(e, -sx, 0); break;
    case KEY_RIGHT: scroll_by(e, sx, 0); break;
    case KEY_UP: scroll_by(e, 0, -sy); break;
    case KEY_DOWN: scroll_by(e, 0, sy); break;
    case KEY_HOME: scroll_by(e, -g.dw, -g.dh); break;
    case KEY_END: scroll_by(e, g.dw, g.dh); break;
    case KEY_PGUP: neighbour(e, -1); break;
    case KEY_PGDN: neighbour(e, 1); break;
    case KEY_TAB:
        e->doc->img->checker = !e->doc->img->checker;
        editor_set_msg(e, MSG_TTL_MS, "%s", e->doc->img->checker ? tr("Checkerboard on")
                                                                 : tr("Checkerboard off"));
        break;
    default:
        break;
    }
    return 1;                               /* nothing of the text's keys */
}

int editor_img_viewer_key(Editor *e, Key k)
{
    if (k.code == ' ' && !k.mods)
        k.code = KEY_PGDN;
    return editor_img_key(e, k);
}

/* ---- the mouse ---------------------------------------------------------------------------- */

void editor_img_wheel(Win *w, int n)
{
    ImgGeom g;

    w->view.iy += (long)n * 3 * unit_h;
    editor_img_geom(w, w->doc, &w->view, &g);
    clamp_scroll(&g, &w->view);
}

void editor_img_press(Editor *e, Win *w, int x, int y)
{
    if (w != e->layout.active)
        editor_focus(e, w);
    e->img_px = x;
    e->img_py = y;
    e->img_ix = iview(e)->ix;
    e->img_iy = iview(e)->iy;
}

void editor_img_drag(Editor *e, int x, int y)
{
    View *v = iview(e);
    ImgGeom g;

    /* the image follows the pointer */
    v->ix = e->img_ix - (long)unit_w * (x - e->img_px);
    v->iy = e->img_iy - (long)unit_h * (y - e->img_py);
    editor_img_geom(e->layout.active, e->doc, v, &g);
    clamp_scroll(&g, v);
}

/* ---- the preview of the file browser ------------------------------------------------------- */

void editor_img_peek(Editor *e)
{
    const char *want = NULL;
    char err[256];

    if (e->sidebar_on && e->sidebar_focus && e->tree.sel < e->tree.n &&
        !e->tree.e[e->tree.sel].is_dir && image_name_like(e->tree.e[e->tree.sel].path))
        want = e->tree.e[e->tree.sel].path;
    if (want && e->peek_path && strcmp(want, e->peek_path) == 0) {
        if (e->peek)
            editor_img_prepare(e->layout.active, e->peek, &e->peek_view);
        return;
    }
    if (!want && !e->peek_path)
        return;
    doc_free(e->peek);
    e->peek = NULL;
    free(e->peek_path);
    e->peek_path = want ? xstrdup(want) : NULL;
    memset(&e->peek_view, 0, sizeof e->peek_view);
    if (!want)
        return;
    e->peek = doc_new();
    if (doc_load_image(e->peek, want, err, sizeof err) < 0) {
        doc_free(e->peek);
        e->peek = NULL;                     /* the pane keeps its document */
        return;
    }
    editor_img_prepare(e->layout.active, e->peek, &e->peek_view);
}

Doc *editor_img_take_peek(Editor *e, const char *path)
{
    Doc *d = e->peek;

    if (!d || !e->peek_path || strcmp(e->peek_path, path) != 0)
        return NULL;
    e->peek = NULL;                         /* the path stays: no new preview of it */
    return d;
}

/* ---- xted --cat ---------------------------------------------------------------------------- */

/* ---- graphics protocols ------------------------------------------------------------------- */

void editor_gfx_frame(Editor *e)
{
    Gfx *g = &e->gfx;
    Win *w[64];
    size_t n, i;
    int any = e->peek != NULL;

    n = layout_wins(&e->layout, w, 64);
    for (i = 0; i < n && i < 64 && !any; i++)
        any = w[i]->doc->img != NULL;
    if (any && g->term) {
        if (g->mode == GFX_AUTO && !g->found && !g->asked) {
            if (gfx_preset(getenv("TMUX"), getenv("STY")) >= 0) {
                g->found = GFX_BLOCKS;
            } else {
                /* the answers come as KEY_REPLY; half blocks until then */
                term_write(GFX_QUERY, sizeof GFX_QUERY - 1);
                g->asked = g->sized = 1;
            }
        }
        if (!g->cw && term_cell_px(&g->cw, &g->ch) < 0 && !g->sized &&
            gfx_proto(g) != GFX_BLOCKS) {
            g->cw = g->ch = 0;
            term_write("\x1b[16t", 5);
            g->sized = 1;
        }
    }
    if (gfx_proto(g) == GFX_BLOCKS)
        editor_img_units(1, 2);
    else
        editor_img_units(g->cw ? g->cw : 10, g->ch ? g->ch : 20);
}

void editor_gfx_reply(Editor *e, const char *s, size_t n)
{
    gfx_reply(&e->gfx, s, n, getenv("TERM_PROGRAM"), getenv("LC_TERMINAL"));
}

void editor_gfx_sync(Editor *e)
{
    Gfx *g = &e->gfx;
    char buf[1024];

    if (term_cell_px(&g->cw, &g->ch) < 0)
        g->cw = g->ch = 0;
    if (g->mode == GFX_AUTO && gfx_preset(getenv("TMUX"), getenv("STY")) >= 0)
        g->found = GFX_BLOCKS;
    else if ((g->mode == GFX_AUTO || (g->mode != GFX_BLOCKS && !g->cw)) &&
             term_query(GFX_QUERY, buf, sizeof buf, 300) > 0)
        gfx_reply(g, buf, strlen(buf), getenv("TERM_PROGRAM"), getenv("LC_TERMINAL"));
}

/* xted --cat with a graphics protocol: the image as wide as the terminal at most and lower
 * than it, under the cursor, which goes past it. */
static void print_gfx(const Editor *e, ImgDoc *gd, int width, SBuf *out)
{
    int proto = gfx_proto(&e->gfx), cw = e->gfx.cw ? e->gfx.cw : 10;
    int ch = e->gfx.ch ? e->gfx.ch : 20, maxh = (e->rows > 2 ? e->rows - 1 : 23) * ch;
    int w = gd->im.w, h = gd->im.h, cols, rows, x, y;
    long num = 1, den = 1;
    unsigned char *px = gd->im.px, *rgba;

    if ((long)w > (long)width * cw) {
        num = (long)width * cw;
        den = w;
    }
    if ((long long)h * num > (long long)maxh * den) {
        num = maxh;
        den = h;
    }
    if (num < den) {
        free(gd->sc);
        gd->sc = image_shrink(&gd->im, (int)num, (int)den, &w, &h);
        gd->snum = gd->sden = 0;
        px = gd->sc;
    }
    editor_img_units(cw, ch);           /* the squares of the checkerboard */
    rgba = xmalloc((size_t)w * (size_t)h * 4);
    for (y = 0; y < h; y++)
        for (x = 0; x < w; x++) {
            const unsigned char *p = px + ((size_t)y * (size_t)w + (size_t)x) * 4;
            unsigned char *o = rgba + ((size_t)y * (size_t)w + (size_t)x) * 4;
            Rgb b = backdrop(e, gd, x, y);

            o[0] = (unsigned char)((p[0] * p[3] + b.r * (255 - p[3])) / 255);
            o[1] = (unsigned char)((p[1] * p[3] + b.g * (255 - p[3])) / 255);
            o[2] = (unsigned char)((p[2] * p[3] + b.b * (255 - p[3])) / 255);
            o[3] = 255;
        }
    cols = (w + cw - 1) / cw;
    rows = (h + ch - 1) / ch;
    /* room first (the terminal scrolls), then the image from where it starts */
    for (y = 0; y < rows; y++)
        sbuf_adds(out, "\n");
    sbuf_addf(out, "\x1b[%dA\r\x1b" "7", rows);
    if (proto == GFX_KITTY)
        gfx_kitty(out, rgba, w, h, 1, cols, rows);
    else if (proto == GFX_SIXEL)
        gfx_sixel(out, rgba, w, h);
    else
        gfx_iterm(out, rgba, w, h, cols, rows);
    sbuf_addf(out, "\x1b" "8\x1b[%dB\r", rows);
    free(rgba);
}

void editor_img_print(const Editor *e, Doc *d, int width, int styled, SBuf *out)
{
    ImgDoc *gd = d->img;
    unsigned char *px = gd->im.px;
    int w = gd->im.w, h = gd->im.h, x, y;

    if (!styled) {
        /* the very bytes, as for any other file into a pipe */
        if (gd->raw) {
            sbuf_add(out, (const char *)gd->raw, gd->rawn);
        } else {
            FILE *f = fopen(d->buf.path, "rb");
            char b[65536];
            size_t got;

            while (f && (got = fread(b, 1, sizeof b, f)) > 0)
                sbuf_add(out, b, got);
            if (f)
                fclose(f);
        }
        return;
    }
    if (width < 1)
        width = 80;
    if (gfx_proto(&e->gfx) != GFX_BLOCKS) {
        print_gfx(e, gd, width, out);
        return;
    }
    if (w > width) {
        free(gd->sc);
        gd->sc = image_shrink(&gd->im, width, w, &w, &h);
        gd->snum = gd->sden = 0;
        px = gd->sc;
    }
    for (y = 0; y < h; y += 2) {
        Rgb lf = { 0, 0, 0 }, lb = { 0, 0, 0 };
        int any = 0;

        if (y + 1 >= h)
            sbuf_adds(out, "\x1b[49m");    /* the last row of an odd height: only its top */
        for (x = 0; x < w; x++) {
            Rgb c[2];
            int k;

            for (k = 0; k < 2; k++) {
                const unsigned char *p = px + ((size_t)(y + k < h ? y + k : y) * (size_t)w +
                                               (size_t)x) * 4;
                Rgb b = backdrop(e, gd, x, y + k);

                c[k].r = (unsigned char)((p[0] * p[3] + b.r * (255 - p[3])) / 255);
                c[k].g = (unsigned char)((p[1] * p[3] + b.g * (255 - p[3])) / 255);
                c[k].b = (unsigned char)((p[2] * p[3] + b.b * (255 - p[3])) / 255);
            }
            /* a color only when it is not the one of the cell before */
            if (!any || c[0].r != lf.r || c[0].g != lf.g || c[0].b != lf.b)
                theme_fg(out, e->color_depth, c[0]);
            if (y + 1 < h && (!any || c[1].r != lb.r || c[1].g != lb.g || c[1].b != lb.b))
                theme_bg(out, e->color_depth, c[1]);
            lf = c[0];
            lb = c[1];
            any = 1;
            sbuf_adds(out, "\xe2\x96\x80");
        }
        sbuf_adds(out, "\x1b[0m\n");
    }
}
