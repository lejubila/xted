/* The theme editor (themeedit.h): its keys, the mouse, saving and the page of sample text. */

#include "themeedit.h"
#include "editor.h"
#include "i18n.h"
#include "sys.h"
#include "util.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* steps of Left and Right: hue in tenths of a degree, the others in tenths of a percent; with
 * Shift the bigger one */
static const int step[3][2] = { { 20, 150 }, { 10, 100 }, { 10, 100 } };

void ted_layout(const Editor *e, TedGeom *g)
{
    const ThemeEdit *t = e->ted;
    int P = TED_PAL_ROWS;

    g->x0 = e->cols - TED_W;
    g->y0 = e->text_y;
    g->h = e->rows - EDITOR_BOTTOM(e) - e->text_y;
    g->hsl_y = g->h - 3;
    g->one = 0;
    /* the title, the list, a rule, the palette, then the three lines at the bottom */
    g->listh = g->h - 5 - P;
    if (g->listh >= 3 && e->color_depth != COLOR_NONE) {
        g->pal_rows = P;
    } else if (t && t->mode == TED_PALETTE && g->h - 5 - P >= 1) {
        g->listh = 1;                   /* the palette in place of the list */
        g->one = 1;
        g->pal_rows = P;
    } else {
        g->listh = g->h - 5;
        g->pal_rows = 0;
    }
    if (g->listh < 1)
        g->listh = 1;
    g->pal_y = 2 + g->listh;
}

static int same_rgb(Rgb a, Rgb b)
{
    return a.r == b.r && a.g == b.g && a.b == b.b;
}

int ted_changed(const ThemeEdit *t, size_t i)
{
    if (i == 1 && t->work.has_bg != t->orig.has_bg)
        return 1;
    return !same_rgb(*theme_slot((Theme *)&t->work, i), *theme_slot((Theme *)&t->orig, i));
}

static int unsaved(const ThemeEdit *t)
{
    size_t i;

    if (t->work.has_bg != t->saved.has_bg)
        return 1;
    for (i = 0; i < theme_nkeys(); i++)
        if (!same_rgb(*theme_slot((Theme *)&t->work, i), *theme_slot((Theme *)&t->saved, i)))
            return 1;
    return 0;
}

/* The hue, saturation and lightness of the entry chosen, to adjust it from. */
static void load_hsl(ThemeEdit *t)
{
    theme_rgb_hsl(*theme_slot(&t->work, t->sel), &t->h, &t->s, &t->l);
}

static void push_undo(ThemeEdit *t, size_t key)
{
    if (t->nundo == t->capundo) {
        t->capundo = t->capundo ? t->capundo * 2 : 32;
        t->undo = xrealloc(t->undo, t->capundo * sizeof *t->undo);
    }
    t->undo[t->nundo].key = key;
    t->undo[t->nundo].c = *theme_slot(&t->work, key);
    t->undo[t->nundo].has_bg = t->work.has_bg;
    t->nundo++;
}

/* The colour of entry key is c now (the text colour is also the one of the normal class). */
static void set_color(Editor *e, ThemeEdit *t, size_t key, Rgb c)
{
    *theme_slot(&t->work, key) = c;
    if (key == 0)
        t->work.cls[SC_NORMAL] = c;
    if (key == 1)
        t->work.has_bg = 1;
    render_invalidate(e->render);
}

/* The palette: the colours of the theme being changed, the greys, the hues. */
static void pal_refresh(ThemeEdit *t)
{
    static const int light[6] = { 250, 380, 500, 620, 740, 860 };
    static const int sat[6] = { 650, 750, 800, 800, 750, 700 };
    size_t i, j, n = 0;
    int r, c;

    memset(t->pal_ok, 0, sizeof t->pal_ok);
    for (i = 0; i < theme_nkeys() && n < TED_PAL_COLS; i++) {
        Rgb v = *theme_slot(&t->work, i);

        if (i == 1 && !t->work.has_bg)
            continue;
        for (j = 0; j < n && !same_rgb(t->pal[j], v); j++)
            ;
        if (j == n) {
            t->pal[n] = v;
            t->pal_ok[n++] = 1;
        }
    }
    for (c = 0; c < TED_PAL_COLS; c++) {
        unsigned char v = (unsigned char)(c * 255 / (TED_PAL_COLS - 1));
        Rgb g;

        g.r = g.g = g.b = v;
        t->pal[TED_PAL_COLS + c] = g;
        t->pal_ok[TED_PAL_COLS + c] = 1;
        for (r = 0; r < 6; r++) {
            size_t k = (size_t)(2 + r) * TED_PAL_COLS + (size_t)c;

            t->pal[k] = theme_hsl_rgb(c * 3600 / TED_PAL_COLS, sat[r], light[r]);
            t->pal_ok[k] = 1;
        }
    }
}

static long rgb_dist(Rgb a, Rgb b)
{
    long dr = a.r - b.r, dg = a.g - b.g, db = a.b - b.b;

    return dr * dr + dg * dg + db * db;
}

/* The palette shown: the colour of the cell chosen goes on the screen. */
static void pal_show(Editor *e, ThemeEdit *t)
{
    set_color(e, t, t->sel, t->pal[t->psel]);
}

static void pal_open(Editor *e, ThemeEdit *t)
{
    Rgb cur = *theme_slot(&t->work, t->sel);
    long best = -1, d;
    size_t i;
    TedGeom g;

    if (e->color_depth == COLOR_NONE) {
        editor_set_msg(e, MSG_TTL_MS, "%s", tr("The terminal shows no colours: # writes one"));
        return;
    }
    t->mode = TED_PALETTE;
    ted_layout(e, &g);
    if (g.pal_rows == 0) {
        t->mode = TED_LIST;
        editor_set_err(e, MSG_TTL_MS, "%s", tr("The window is too low for the palette"));
        return;
    }
    pal_refresh(t);
    for (i = 0; i < TED_PAL_N; i++)
        if (t->pal_ok[i] && (best < 0 || (d = rgb_dist(t->pal[i], cur)) < best)) {
            best = rgb_dist(t->pal[i], cur);
            t->psel = i;
        }
    t->pal_before = cur;
    t->pal_before_bg = t->work.has_bg;
    t->adj = -1;
    pal_show(e, t);
    render_invalidate(e->render);
}

/* Out of the palette: with the colour chosen (one step back), or with the one of before. */
static void pal_close(Editor *e, ThemeEdit *t, int keep)
{
    Rgb c = t->pal[t->psel];

    t->mode = TED_LIST;
    set_color(e, t, t->sel, t->pal_before);
    t->work.has_bg = t->pal_before_bg;
    if (keep && (!same_rgb(c, t->pal_before) || (t->sel == 1 && !t->pal_before_bg))) {
        push_undo(t, t->sel);
        set_color(e, t, t->sel, c);
    }
    t->adj = -1;
    load_hsl(t);
    render_invalidate(e->render);
}

/* An arrow in the palette: to the next cell in use that way. */
static void pal_move(ThemeEdit *t, int dx, int dy)
{
    int r = (int)(t->psel / TED_PAL_COLS), c = (int)(t->psel % TED_PAL_COLS), k;

    if (dx) {
        for (c += dx; c >= 0 && c < TED_PAL_COLS; c += dx)
            if (t->pal_ok[r * TED_PAL_COLS + c]) {
                t->psel = (size_t)(r * TED_PAL_COLS + c);
                return;
            }
        return;
    }
    r += dy;
    if (r < 0 || r >= TED_PAL_ROWS)
        return;
    /* the same column, or the last cell of a shorter row */
    for (k = c; k >= 0 && !t->pal_ok[r * TED_PAL_COLS + k]; k--)
        ;
    if (k >= 0)
        t->psel = (size_t)(r * TED_PAL_COLS + k);
}

static void type_color(Editor *e, ThemeEdit *t);

static int pal_key(Editor *e, ThemeEdit *t, Key k)
{
    switch (k.code) {
    case KEY_LEFT: pal_move(t, -1, 0); break;
    case KEY_RIGHT: pal_move(t, 1, 0); break;
    case KEY_UP: pal_move(t, 0, -1); break;
    case KEY_DOWN: pal_move(t, 0, 1); break;
    case KEY_HOME: t->psel -= t->psel % TED_PAL_COLS; break;
    case KEY_END:
        while (t->psel % TED_PAL_COLS < TED_PAL_COLS - 1 && t->pal_ok[t->psel + 1])
            t->psel++;
        break;
    case KEY_ENTER:
    case KEY_TAB:
        pal_close(e, t, 1);
        return 1;
    case '#':
        pal_close(e, t, 0);
        type_color(e, t);
        return 1;
    case KEY_ESC:
    case CTRL('q'):
        pal_close(e, t, 0);
        return 1;
    default:
        return 1;
    }
    pal_show(e, t);
    return 1;
}

static void move_sel(ThemeEdit *t, long to, int listh)
{
    long n = (long)theme_nkeys();

    if (to < 0)
        to = 0;
    if (to >= n)
        to = n - 1;
    t->sel = (size_t)to;
    if (t->sel < t->top)
        t->top = t->sel;
    if (t->sel >= t->top + (size_t)listh)
        t->top = t->sel - (size_t)listh + 1;
    t->adj = -1;
    load_hsl(t);
}

static void adjust(Editor *e, ThemeEdit *t, int dir, int big)
{
    int d = step[t->chan][big] * dir;

    if ((long)t->sel != t->adj) {
        push_undo(t, t->sel);               /* a run of steps is one step back */
        t->adj = (long)t->sel;
    }
    if (t->chan == TED_HUE) {
        t->h = ((t->h + d) % 3600 + 3600) % 3600;
    } else {
        int *v = t->chan == TED_SAT ? &t->s : &t->l;

        *v += d;
        *v = *v < 0 ? 0 : *v > 1000 ? 1000 : *v;
    }
    set_color(e, t, t->sel, theme_hsl_rgb(t->h, t->s, t->l));
}

static int parse_hex(const char *s, Rgb *c)
{
    unsigned v;
    int len;

    while (*s == ' ')
        s++;
    if (*s == '#')
        s++;
    if (strlen(s) != 6 || strspn(s, "0123456789abcdefABCDEF") != 6 ||
        sscanf(s, "%6x%n", &v, &len) != 1 || len != 6)
        return -1;
    c->r = (unsigned char)(v >> 16);
    c->g = (unsigned char)(v >> 8);
    c->b = (unsigned char)v;
    return 0;
}

/* Enter: the colour written as #rrggbb, shown while it is typed (editor_ted_frame). */
static void type_color(Editor *e, ThemeEdit *t)
{
    char init[16], out[32];
    Rgb c = *theme_slot(&t->work, t->sel);

    snprintf(init, sizeof init, "#%02x%02x%02x", c.r, c.g, c.b);
    t->typing = 1;
    t->before = c;
    t->before_bg = t->work.has_bg;
    if (editor_prompt(e, tr("Colour (#rrggbb): "), init, out, sizeof out) == 0 ||
        parse_hex(out, &c) < 0) {
        t->typing = 0;
        set_color(e, t, t->sel, t->before);
        t->work.has_bg = t->before_bg;
        return;
    }
    t->typing = 0;
    set_color(e, t, t->sel, t->before);     /* the step back goes to the colour before */
    t->work.has_bg = t->before_bg;
    push_undo(t, t->sel);
    t->adj = -1;
    set_color(e, t, t->sel, c);
    load_hsl(t);
}

void editor_ted_frame(Editor *e)
{
    ThemeEdit *t = e->ted;
    Rgb c;

    if (!t || !t->typing || !e->prompt_on)
        return;
    c = parse_hex(e->prompt_text, &c) == 0 ? c : t->before;
    if (!same_rgb(c, *theme_slot(&t->work, t->sel)))
        set_color(e, t, t->sel, c);
}

static void undo(Editor *e, ThemeEdit *t, int listh)
{
    TedUndo *u;

    if (t->nundo == 0) {
        editor_set_msg(e, MSG_TTL_MS, "%s", tr("Nothing to undo"));
        return;
    }
    u = &t->undo[--t->nundo];
    set_color(e, t, u->key, u->c);
    t->work.has_bg = u->has_bg;
    t->adj = -1;
    move_sel(t, (long)u->key, listh);
}

/* Del: the entry as it was in the theme it started from. */
static void reset(Editor *e, ThemeEdit *t)
{
    if (!ted_changed(t, t->sel))
        return;
    push_undo(t, t->sel);
    t->adj = -1;
    set_color(e, t, t->sel, *theme_slot(&t->orig, t->sel));
    if (t->sel == 1)
        t->work.has_bg = t->orig.has_bg;
    load_hsl(t);
}

/* The sample pages: code (PHP has nearly every class: preprocessor, keywords, types, variables,
 * functions, constants, numbers, strings, comments, operators), and Markdown below it. */
static const char sample_code[] =
    "<?php\n"
    "namespace App;\n"
    "\n"
    "/* comment */\n"
    "const LIMIT = 42;\n"
    "\n"
    "class Greeter extends Base\n"
    "{\n"
    "    private string $name = \"world\";\n"
    "\n"
    "    public function hello(int $n): ?string\n"
    "    {\n"
    "        // a line comment\n"
    "        if ($n === 0 || $n > LIMIT) {\n"
    "            return null;\n"
    "        }\n"
    "        $ok = true;\n"
    "        return str_repeat(\"Hi \" . $this->name, $n + 1);\n"
    "    }\n"
    "}\n";

void editor_cmd_theme_edit(Editor *e)
{
    ThemeEdit *t;
    SBuf s = SBUF_INIT;

    if (e->ted)
        return;
    if (e->cols < TED_W + 30 || e->rows < 14) {
        editor_set_err(e, MSG_TTL_MS, "%s", tr("The window is too small for the theme editor"));
        return;
    }
    t = xmalloc(sizeof *t);
    memset(t, 0, sizeof *t);
    t->orig = *e->theme;
    snprintf(t->orig_name, sizeof t->orig_name, "%s", e->theme->name);
    t->orig.name = t->orig_name;
    t->work = t->saved = t->orig;
    t->work.name = t->name;
    /* a theme of the user keeps its name; one of xted's is saved under another */
    if (theme_name_kind(t->orig_name) == 1)
        snprintf(t->name, sizeof t->name, "%s", t->orig_name);
    else
        snprintf(t->name, sizeof t->name, tr("%s-mine"), t->orig_name);
    t->adj = -1;
    load_hsl(t);
    pal_refresh(t);
    e->ted = t;
    e->theme = &t->work;
    editor_store_view(e);
    t->back = e->doc;
    editor_relayout(e);
    t->preview = editor_info_page(e, tr("[Theme preview]"), sample_code);
    doc_set_syntax(t->preview, syn_by_name("PHP"));
    /* the Markdown page in a pane below, when there is room for it */
    if (editor_split_at(e, 0, 60) == 0) {
        t->win2 = e->layout.active;
        sbuf_addf(&s, "# %s\n\n", tr("Theme preview"));
        sbuf_addf(&s, "%s\n\n", tr("Text with *emphasis*, **bold**, `inline code` and a "
                                   "[link](https://example.org)."));
        sbuf_adds(&s, "> quote\n");
        sbuf_add(&s, "", 1);
        t->preview_md = editor_info_page(e, tr("[Theme preview: Markdown]"), s.p);
        doc_set_syntax(t->preview_md, syn_by_name("Markdown"));
        sbuf_free(&s);
    }
    editor_relayout(e);
    render_invalidate(e->render);
}

/* Closes the panel: the theme in use is the one chosen (the one saved, if it was); the pane of
 * the Markdown page goes, the sample pages too, and the document of before is shown again. */
static void ted_close(Editor *e)
{
    ThemeEdit *t = e->ted;
    Win *w[64];
    size_t i, n;
    int back = 0, has2 = 0;

    e->ted = NULL;
    e->theme = theme_get(e->theme_idx);
    n = layout_wins(&e->layout, w, 64);
    for (i = 0; i < n && i < 64; i++)
        has2 |= w[i] == t->win2;
    if (has2 && layout_count(&e->layout) > 1) {
        editor_store_view(e);
        layout_close(&e->layout, t->win2);
        editor_reload_view(e);
    }
    for (i = 0; i < e->ndocs; i++)
        back |= e->docs[i] == t->back;
    for (i = 0; i < e->ndocs; i++)
        if (e->docs[i] == t->preview_md) {
            editor_close_doc(e, t->preview_md);
            break;
        }
    for (i = 0; i < e->ndocs; i++)
        if (e->docs[i] == t->preview) {
            editor_close_doc(e, t->preview);
            break;
        }
    if (back)
        editor_activate(e, t->back);
    free(t->undo);
    free(t);
    editor_relayout(e);
    render_invalidate(e->render);
}

void editor_ted_free(Editor *e)
{
    if (e->ted) {
        free(e->ted->undo);
        free(e->ted);
        e->ted = NULL;
    }
}

int editor_ted_save(Editor *e, const char *name, char *err, size_t errlen)
{
    ThemeEdit *t = e->ted;
    SBuf s = SBUF_INIT;
    char *dir, *path;
    size_t n;
    FILE *f;
    int ok, idx;

    if (!name[0] || name[0] == '.' || strpbrk(name, "/\\:*?\"<>|\n") ||
        strlen(name) >= sizeof t->name) {
        snprintf(err, errlen, "%s", tr("not a name for a file"));
        return -1;
    }
    if (!e->cfgdir) {
        snprintf(err, errlen, "%s", tr("no configuration folder"));
        return -1;
    }
    n = strlen(e->cfgdir) + strlen(name) + 16;
    dir = xmalloc(n);
    path = xmalloc(n);
    snprintf(dir, n, "%s/themes", e->cfgdir);
    snprintf(path, n, "%s/%s", dir, name);
    sys_mkdir(e->cfgdir, 0700);
    sys_mkdir(dir, 0755);
    theme_write(&t->work, name, &s);
    f = fopen(path, "wb");
    ok = f && fwrite(s.p, 1, s.len, f) == s.len;
    ok = (f && fclose(f) == 0) && ok;
    sbuf_free(&s);
    free(path);
    if (!ok) {
        snprintf(err, errlen, "%s", tr("cannot write it"));
        free(dir);
        return -1;
    }
    /* the themes of the user read again: the new one is the theme in use */
    theme_clear_user();
    theme_load_dir(dir, NULL, NULL);
    free(dir);
    idx = theme_by_name(name);
    if (idx >= 0 && (size_t)idx != e->theme_idx) {
        e->theme_idx = (size_t)idx;
        e->pend |= PEND_THEME;
    }
    snprintf(t->name, sizeof t->name, "%s", name);
    t->saved = t->work;
    return 0;
}

static void save(Editor *e, ThemeEdit *t)
{
    char name[sizeof t->name + 32], q[300], err[160];
    int kind;

    if (editor_prompt(e, tr("Theme name: "), t->name, name, sizeof name) == 0)
        return;
    kind = theme_name_kind(name);
    if (kind) {
        snprintf(q, sizeof q, kind == 1 ? tr("The theme «%s» exists. Overwrite? (y = yes, n = no)")
                                        : tr("«%s» is a theme of xted: yours takes its place. "
                                             "Go on? (y = yes, n = no)"), name);
        if (editor_ask(e, q, "sn") != 's')
            return;
    }
    if (editor_ted_save(e, name, err, sizeof err) < 0)
        editor_set_err(e, MSG_TTL_MS, tr("The theme was not saved: %s"), err);
    else
        editor_set_msg(e, MSG_TTL_MS, tr("Theme «%s» saved, and in use"), name);
}

static void quit_panel(Editor *e, ThemeEdit *t)
{
    if (unsaved(t) &&
        editor_ask(e, tr("The changes to the theme are not saved. Close? (y = yes, n = no)"), "sn")
        != 's')
        return;
    ted_close(e);
}

int editor_ted_key(Editor *e, Key k)
{
    ThemeEdit *t = e->ted;
    int shift = (k.mods & MOD_SHIFT) != 0, listh;
    TedGeom g;

    if (!t)
        return 0;
    if (t->mode == TED_PALETTE)
        return pal_key(e, t, k);
    ted_layout(e, &g);
    listh = g.listh;
    switch (k.code) {
    case KEY_UP: move_sel(t, (long)t->sel - 1, listh); break;
    case KEY_DOWN: move_sel(t, (long)t->sel + 1, listh); break;
    case KEY_PGUP: move_sel(t, (long)t->sel - listh, listh); break;
    case KEY_PGDN: move_sel(t, (long)t->sel + listh, listh); break;
    case KEY_HOME: move_sel(t, 0, listh); break;
    case KEY_END: move_sel(t, (long)theme_nkeys() - 1, listh); break;
    case KEY_LEFT: adjust(e, t, -1, shift); break;
    case KEY_RIGHT: adjust(e, t, 1, shift); break;
    case KEY_TAB:
        t->chan = (t->chan + (shift ? 2 : 1)) % 3;
        break;
    case KEY_ENTER: pal_open(e, t); break;
    case '#': type_color(e, t); break;
    case KEY_DEL: reset(e, t); break;
    case ' ':
        /* the background: the theme's own, or the terminal's */
        if (t->sel == 1) {
            push_undo(t, 1);
            t->adj = -1;
            t->work.has_bg = !t->work.has_bg;
            render_invalidate(e->render);
        }
        break;
    case CTRL('z'): undo(e, t, listh); break;
    case CTRL('s'): save(e, t); break;
    case KEY_ESC:
    case CTRL('q'):
        quit_panel(e, t);
        break;
    default:
        break;
    }
    if (e->ted && t->mode == TED_LIST)
        pal_refresh(t);
    return 1;
}

void editor_ted_mouse(Editor *e, const MouseEv *ev)
{
    ThemeEdit *t = e->ted;
    int r, cx, cell;
    TedGeom g;

    ted_layout(e, &g);
    r = ev->y - g.y0;
    cx = ev->x - g.x0;
    cell = -1;
    if (g.pal_rows && r >= g.pal_y && r < g.pal_y + g.pal_rows && cx >= 1 &&
        cx < TED_PAL_X(TED_PAL_COLS) && (cx - 1) % 3 < 2)
        cell = (r - g.pal_y) * TED_PAL_COLS + (cx - 1) / 3;
    if (ev->kind == MOUSE_PRESS && ev->button == 0 && cell >= 0 && t->pal_ok[cell]) {
        /* a colour clicked: the entry chosen has it, one step back */
        if (t->mode != TED_PALETTE) {
            t->pal_before = *theme_slot(&t->work, t->sel);
            t->pal_before_bg = t->work.has_bg;
        }
        t->psel = (size_t)cell;
        pal_close(e, t, 1);
        pal_refresh(t);
        return;
    }
    if (t->mode == TED_PALETTE) {
        if (ev->kind != MOUSE_PRESS)
            return;
        pal_close(e, t, 0);             /* elsewhere: the palette is left */
        ted_layout(e, &g);
    }
    if (ev->kind == MOUSE_WHEEL_UP || ev->kind == MOUSE_WHEEL_DOWN) {
        move_sel(t, (long)t->sel + (ev->kind == MOUSE_WHEEL_UP ? -1 : 1), g.listh);
        return;
    }
    if (ev->kind != MOUSE_PRESS || ev->button != 0 || ev->x < g.x0)
        return;
    if (r >= 1 && r <= g.listh && t->top + (size_t)(r - 1) < theme_nkeys())
        move_sel(t, (long)(t->top + (size_t)(r - 1)), g.listh);
    else if (r == g.hsl_y)
        t->chan = cx * 3 / TED_W;               /* the hue line: a third each */
}
