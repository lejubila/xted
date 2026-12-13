#include "sys.h"
#include "editor.h"
#include "version.h"
#include "json.h"
#include "md.h"
#include "edit.h"
#include "imports.h"
#include "cfgsave.h"
#include "commands.h"
#include "ipc.h"
#include "unsaved.h"
#include "themeedit.h"
#include "config.h"
#include "editorconfig.h"
#include "indent.h"
#include "lineedit.h"
#include "cursors.h"
#include "find.h"
#include "fold.h"
#include "format.h"
#include "git.h"
#include "hex.h"
#include "image.h"
#include "menu.h"
#include "i18n.h"
#include "mouse.h"
#include "run.h"
#include "session.h"
#include "stdsym.h"
#include "utf8.h"
#include "util.h"
#include "wrap.h"

#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdlib.h>
#include <unistd.h>

#include <stdarg.h>
#include <stdio.h>
#include <sys/stat.h>
#include <string.h>
#include <time.h>

void editor_set_msg(Editor *e, long ttl_ms, const char *fmt, ...)
{
    va_list ap;

    va_start(ap, fmt);
    vsnprintf(e->msg, sizeof e->msg, fmt, ap);
    va_end(ap);
    e->msg_until = ttl_ms ? mono_ms() + ttl_ms : 0;
    e->msg_err = 0;
}

/* A message that reports a failure, as editor_set_msg but in the colour of errors. */
void editor_set_err(Editor *e, long ttl_ms, const char *fmt, ...)
{
    va_list ap;

    va_start(ap, fmt);
    vsnprintf(e->msg, sizeof e->msg, fmt, ap);
    va_end(ap);
    e->msg_until = ttl_ms ? mono_ms() + ttl_ms : 0;
    e->msg_err = 1;
}

static Line *cur_line(Editor *e)
{
    return &e->buf->lines[e->cy];
}

/* Size of the active pane's text area. */
static size_t text_rows(const Editor *e)
{
    Win *w = e->layout.active;

    return w && w->h >= 2 ? (size_t)w->h - 1 : 1;
}

static size_t text_cols(const Editor *e)
{
    Win *w = e->layout.active;

    return w ? (size_t)win_text_w(w) : 1;
}

size_t editor_view_col(const Buffer *b, const View *v, int tabw)
{
    const Line *l = &b->lines[v->cy];

    return utf8_cols(l->s, l->len, v->cx, tabw);
}

size_t editor_cursor_col(const Editor *e)
{
    const Line *l = &e->buf->lines[e->cy];
    int ww = e->layout.active ? win_wrap_w(e->layout.active) : 0;

    if (ww > 0) {
        WrapSeg g;

        wrap_find(l, ww, e->tabw, e->cx, &g);
        return wrap_col(l, e->tabw, &g, e->cx);
    }
    return utf8_cols(l->s, l->len, e->cx, e->tabw);
}

int editor_cell(const Win *w, const View *v, size_t row, size_t col, size_t *y, size_t *x)
{
    const Buffer *b = &w->doc->buf;
    int ww = win_wrap_w(w), tabw = w->doc->tabw, in = 1;
    const Line *l;
    VPos top, p;
    WrapSeg g;

    top.y = v->rowoff < b->nlines ? v->rowoff : b->nlines - 1;
    top.k = ww > 0 ? v->rowsub : 0;
    if (ww <= 0) {
        size_t yy = fold_nth(b, top.y, row);

        if (yy >= b->nlines) {
            yy = fold_head(b, b->nlines - 1);
            in = 0;
        }
        l = &b->lines[yy];
        *y = yy;
        *x = utf8_byte_at_col(l->s, l->len, v->coloff + col, tabw);
        return in;
    }
    p = top;
    vpos_down(b, ww, tabw, &p, row);
    if (vpos_count(b, ww, tabw, top, p, row + 1) < row)
        in = 0;                     /* the text ends above the row */
    l = &b->lines[p.y];
    wrap_nth(l, ww, tabw, p.k, &g);
    *y = p.y;
    *x = wrap_byte(l, tabw, &g, col);
    return in;
}

int editor_screen_at(const Win *w, const View *v, size_t y, size_t x, size_t *row, size_t *col)
{
    const Buffer *b = &w->doc->buf;
    int ww = win_wrap_w(w), tabw = w->doc->tabw;
    size_t th = w->h >= 2 ? (size_t)w->h - 1 : 1, tw = (size_t)win_text_w(w);
    const Line *l;

    if (y >= b->nlines)
        return 0;
    l = &b->lines[y];
    if (ww <= 0) {
        size_t c = utf8_cols(l->s, l->len, x, tabw);

        if (y < v->rowoff || c < v->coloff)
            return 0;
        *row = fold_count(b, v->rowoff, y);
        *col = c - v->coloff;
        return *row < th;
    }
    {
        VPos top, cur;
        WrapSeg g;

        top.y = v->rowoff;
        top.k = v->rowsub;
        cur = vpos_of(b, ww, tabw, y, x);
        if (cur.y < top.y || (cur.y == top.y && cur.k < top.k))
            return 0;
        *row = vpos_count(b, ww, tabw, top, cur, th);
        if (*row >= th)
            return 0;
        wrap_find(l, ww, tabw, x, &g);
        *col = wrap_col(l, tabw, &g, x);
        if (*col >= tw)
            *col = tw - 1;          /* blanks hanging past the edge */
        return 1;
    }
}

/* ---- views, documents, panes ------------------------------------------- */

/* Brings a view back inside the text: another pane may have shortened it. */
static void view_clamp(const Buffer *b, View *v)
{
    const Line *l;

    if (v->cy >= b->nlines)
        v->cy = b->nlines - 1;
    l = &b->lines[v->cy];
    if (v->cx > l->len)
        v->cx = l->len;
    while (v->cx > 0 && v->cx < l->len && ((unsigned char)l->s[v->cx] & 0xC0) == 0x80)
        v->cx--;
    if (v->sel_on && v->ay >= b->nlines)
        v->sel_on = 0;
    if (v->sel_on && v->ax > b->lines[v->ay].len)
        v->sel_on = 0;
    if (v->rowoff >= b->nlines)
        v->rowoff = b->nlines - 1;
}

void editor_store_view(Editor *e)
{
    Win *w = e->layout.active;
    View *v = &w->view;

    v->cy = e->cy;
    v->cx = e->cx;
    v->want_col = e->want_col;
    v->rowoff = e->rowoff;
    v->rowsub = e->rowsub;
    v->coloff = e->coloff;
    v->sel_on = e->sel_on;
    v->ay = e->ay;
    v->ax = e->ax;
    w->doc->last = *v;
}

/* Makes w the active pane: its document and view become the live ones. */
static void load_win(Editor *e, Win *w)
{
    View *v = &w->view;

    e->layout.active = w;
    e->doc = w->doc;
    e->buf = &w->doc->buf;
        view_clamp(e->buf, v);
    e->cy = v->cy;
    e->cx = v->cx;
    e->want_col = v->want_col;
    e->rowoff = v->rowoff;
    e->rowsub = v->rowsub;
    e->coloff = v->coloff;
    e->sel_on = v->sel_on;
    e->ay = v->ay;
    e->ax = v->ax;
    e->paste_valid = 0;
    e->match_on = 0;
    e->tabw = w->doc->tabw;
    e->snip.on = 0;
    complete_close(&e->comp);
    cur_clear(e);
}

/* Shows d in the active pane. */
static void show_doc(Editor *e, Doc *d)
{
    Win *w = e->layout.active;

    editor_store_view(e);
    buf_undo_close(e->buf);
    w->doc = d;
    w->view = d->last;
    load_win(e, w);
}

void editor_activate(Editor *e, Doc *d)
{
    if (d != e->doc)
        show_doc(e, d);
}

static size_t doc_index(const Editor *e, const Doc *d)
{
    size_t i;

    for (i = 0; i < e->ndocs; i++)
        if (e->docs[i] == d)
            return i;
    return 0;
}

static Doc *add_doc(Editor *e, Doc *d)
{
    if (e->ndocs == e->docs_cap) {
        e->docs_cap = e->docs_cap ? e->docs_cap * 2 : 8;
        e->docs = xrealloc(e->docs, e->docs_cap * sizeof *e->docs);
    }
    e->docs[e->ndocs++] = d;
    return d;
}

/* Layout of the screen: tab bar, panes, message row. */
static int tabbar_visible(const Editor *e)
{
    return e->ndocs >= 2 && e->rows >= 6 && !e->viewer;
}

static void relayout(Editor *e)
{
    int mb = menu_bar_shown(e), y0 = mb + tabbar_visible(e), x0 = 0;
    int h = e->rows - y0 - EDITOR_BOTTOM(e);
    int sb = e->sidebar_on ? e->sidebar_cols : 0, rp;

    if (sb > e->cols / 2)
        sb = e->cols / 2;
    x0 = sb > 0 ? sb + 1 : 0;
    rp = e->ted ? TED_W + 1 : 0;            /* the theme editor on the right, and its rule */
    e->text_x = x0;
    e->text_y = y0;
    e->menu_y = mb ? 0 : -1;
    e->tab_y = tabbar_visible(e) ? mb : -1;
    e->sidebar_w = sb;
    if (h < 2)
        h = 2;
    layout_compute(&e->layout, x0, y0, e->cols - x0 - rp > 0 ? e->cols - x0 - rp : 1, h);
}

void editor_init(Editor *e)
{
    Doc *d = doc_new();

    memset(e, 0, sizeof *e);
    add_doc(e, d);
    layout_init(&e->layout, d);
    load_win(e, e->layout.active);
    e->tabw = 8;
    e->rows = 24;
    e->cols = 80;
    e->clipboard_osc52 = 1;
    e->mouse_on = 1;
    e->menu.open = -1;
    e->sidebar_cols = SIDEBAR_W;
    e->theme = theme_get(0);
    e->color_depth = theme_detect_depth();
    e->colors_mode = -1;
    e->render = render_create();
    keymap_init(&e->km);
    config_init(&e->cfg);
    relayout(e);
}

void editor_free(Editor *e)
{
    size_t i;

    layout_free(&e->layout);
    if (e->upd.on)
        shell_close(&e->upd.job);
    sbuf_free(&e->upd.out);
    editor_ted_free(e);
    editor_cmdlist_free(e);
    doc_free(e->peek);
    free(e->peek_path);
    e->peek = NULL;
    e->peek_path = NULL;
    free(e->sn_proj);
    e->sn_proj = NULL;
    snip_set_user_dir(NULL);
    recover_release_all();              /* the copies stay: a quit has removed them already */
    free(e->rec_keys);
    free(e->unsaved_idx);
    free(e->recent);
    recent_free(&e->recent_list);
    free(e->jumps);
    for (i = 0; i < e->ndocs; i++)
        doc_free(e->docs[i]);
    free(e->docs);
    files_scan_free(e->fscan);
    free(e->dests);
    free(e->proj);
    picker_free(&e->picker);
    free(e->outline);
    free(e->pal);
    free(e->theme_list);
    find_free(e);
    complete_free(&e->comp);
    cur_clear(e);
    run_kill(e);
    ai_free(e);
    keymap_free(&e->km);
    macro_free(&e->mrec);
    macro_free(&e->mlast);
    config_free(&e->cfg);
    free(e->cfgdir);
    e->theme = theme_get(0);
    theme_clear_user();
    syn_clear_user();
    tree_free(&e->tree);
    free(e->root);
    clip_free(&e->clip);
    render_free(e->render);
    e->render = NULL;
}

static int same_file(const char *a, const char *b)
{
    char *ra = sys_realpath(a, NULL), *rb = sys_realpath(b, NULL);
    int r = ra && rb && strcmp(ra, rb) == 0;

    free(ra);
    free(rb);
    return r;
}

/* d at the top of the recent files; pos (line, byte) is where its cursor is, NULL keeps the one
 * the list has. Not for documents with no file or one not written yet. */
static void recent_doc(Editor *e, const Doc *d, const size_t *pos)
{
    char *abs;

    if (!e->recent || !d->buf.path || d->buf.is_new || d->scratch)
        return;
    abs = sys_realpath(d->buf.path, NULL);
    if (abs)
        recent_note(e->recent, abs, pos);
    free(abs);
}

/* Where the cursor of d is: the editor's for the active document. */
static void doc_cursor(const Editor *e, const Doc *d, size_t *pos)
{
    pos[0] = d == e->doc ? e->cy : d->last.cy;
    pos[1] = d == e->doc ? e->cx : d->last.cx;
}

static void note_doc(Editor *e, const Doc *d)
{
    char kn[40] = "";
    Key k;

    if (d->buf.is_new) {
        editor_set_msg(e, MSG_TTL_MS, tr("New file"));
    } else if (d->buf.has_nul) {
        if (keymap_first(&e->km, command_by_id("hex"), &k))
            key_format(k, 1, kn, sizeof kn);
        if (kn[0])
            editor_set_err(e, MSG_TTL_MS, tr("The file contains NUL bytes (binary?): %s shows "
                                             "it in hex"), kn);
        else
            editor_set_err(e, MSG_TTL_MS, "%s", tr("The file contains NUL bytes (binary?)"));
    } else if (d->readonly) {
        editor_set_msg(e, MSG_TTL_MS, tr("File is read-only"));
    }
}

/* An untouched, unnamed, empty document is replaced by the first file opened. */
static int is_blank_doc(const Doc *d)
{
    return !d->buf.path && !d->buf.modified && !d->scratch && !d->title && d->buf.nlines == 1 &&
           d->buf.lines[0].len == 0;
}

/* How many panes show d. */
static size_t doc_panes(Editor *e, const Doc *d)
{
    Win *w[64];
    size_t n = layout_wins(&e->layout, w, 64), k, c = 0;

    for (k = 0; k < n && k < 64; k++)
        c += w[k]->doc == d;
    return c;
}

/* What the .xted of the document's project says for its language; 0 if there is none. */
static int project_lang(const Doc *d, LangCfg *out)
{
    Config c;
    char *f;

    if (d->scratch || !d->buf.path || !(f = cfgsave_find_project(d->buf.path)))
        return 0;
    config_init(&c);
    config_load_file(&c, f);
    *out = config_lang(&c, d->syn ? syn_name(d->syn) : NULL);
    config_free(&c);
    free(f);
    return 1;
}

/* The settings of the language the document turned out to be in. */
static void apply_cfg(Editor *e, Doc *d);

void editor_apply_cfg(Editor *e, Doc *d)
{
    apply_cfg(e, d);
}

static void apply_cfg(Editor *e, Doc *d)
{
    /* a file of no language is "Text", as the status bar says: its section is [Text] */
    LangCfg l = config_lang(&e->cfg, syn_name(d->syn)), pl;
    EcProps ec;
    int tabw, expand, iw, trim, final_nl;

    /* what the project's .xted says wins over the user's configuration, which wins over
     * .editorconfig, then the style the file has, then the defaults; a command given in this
     * session wins over all */
    if (project_lang(d, &pl))
        config_merge(&l, &pl);
    tabw = l.tab_width;
    expand = l.expand_tab;
    iw = l.indent_width;
    trim = l.trim_trailing_space;
    final_nl = l.final_newline;
    if (d->det.set && !(l.set & CFG_EXPAND_TAB)) {
        expand = d->det.expand;
        if (!(l.set & CFG_INDENT_WIDTH) && d->det.expand)
            iw = d->det.width;
    }
    if (!d->scratch && editorconfig_lookup(d->buf.path, &ec) > 0) {
        if (ec.expand >= 0 && !(l.set & CFG_EXPAND_TAB))
            expand = ec.expand;
        if (ec.size > 0 && !(l.set & CFG_INDENT_WIDTH))
            iw = ec.size;
        if (ec.tab_width > 0 && !(l.set & CFG_TAB_WIDTH))
            tabw = ec.tab_width;
        else if (ec.size > 0 && ec.expand == 1 && !(l.set & CFG_TAB_WIDTH))
            tabw = ec.size;
        if (ec.trim >= 0 && !(l.set & CFG_TRIM))
            trim = ec.trim;
        if (ec.final_nl >= 0 && !(l.set & CFG_FINAL_NL))
            final_nl = ec.final_nl;
    }
    if (d->man.set) {
        expand = d->man.expand;
        if (d->man.width > 0)
            iw = d->man.width;
        if (d->man.tabw > 0)
            tabw = d->man.tabw;
    }
    d->tabw = tabw;
    d->expand_tab = expand;
    d->indent_w = iw > 0 ? iw : tabw;
    d->trim_space = trim;
    d->final_nl = final_nl;
    d->autosuggest = d->man_sug ? d->man_sug == 1 : l.autosuggest;
    d->autopair = d->man_pair ? d->man_pair == 1 : l.autopair;
    d->numbers = !d->scratch && (e->man_numbers ? e->man_numbers == 1 : l.line_numbers);
    d->invisibles = !d->scratch && (e->man_invis ? e->man_invis == 1 : l.invisibles);
    d->wrap = !d->scratch && !d->md && (d->man_wrap ? d->man_wrap == 1 : l.wrap);
    if (d->hex || d->img)
        d->numbers = d->wrap = 0;           /* the hex rows have their offsets */
    snprintf(d->format, sizeof d->format, "%s",
             d->scratch ? "" : d->man_format[0] ? d->man_format : l.format);
    d->suggest_min = l.suggest_min;
    if (d == e->doc)
        e->tabw = d->tabw;
}

static void report_cfg(const char *msg, void *ctx)
{
    config_error(&((Editor *)ctx)->cfg, 0, msg);
}

void editor_load_config(Editor *e)
{
    size_t i;
    char msg[200];

    free(e->cfgdir);
    e->cfgdir = config_dir();
    e->theme = theme_get(0);
    e->theme_idx = 0;
    theme_clear_user();
    syn_clear_user();
    i18n_init(e->cfgdir);
    if (e->cfgdir) {
        size_t sn = strlen(e->cfgdir) + 16;
        char *sub = xmalloc(sn);

        config_load(&e->cfg, e->cfgdir);
        snprintf(sub, sn, "%s/themes", e->cfgdir);
        theme_load_dir(sub, report_cfg, e);
        snprintf(sub, sn, "%s/syntax", e->cfgdir);
        syn_load_dir(sub, report_cfg, e);
        snprintf(sub, sn, "%s/snippets", e->cfgdir);
        snip_set_user_dir(sub);
        free(sub);
    } else {
        snip_set_user_dir(NULL);
    }
    if (i18n_set(e->cfg.language[0] ? e->cfg.language : "auto") < 0 && e->cfg.language[0] &&
        strcmp(e->cfg.language, "auto") != 0) {
        char lm[100];

        snprintf(lm, sizeof lm, tr("language «%s» not found"), e->cfg.language);
        config_error(&e->cfg, 0, lm);
    }
    if (e->cfg.clipboard >= 0)
        e->clipboard_osc52 = e->cfg.clipboard;
    if (e->cfg.mouse >= 0)
        e->mouse_on = e->cfg.mouse;
    if (e->cfg.colors >= 0) {
        e->colors_mode = e->cfg.colors;
        e->color_depth = e->cfg.colors;
    }
    if (e->cfg.glyphs >= 0)
        e->glyphs = e->cfg.glyphs;
    if (e->cfg.keybar >= 0)
        e->keybar = e->cfg.keybar;
    if (e->cfg.images >= 0)
        e->gfx.mode = e->cfg.images;
    if (e->cfg.theme[0]) {
        int t = theme_by_name(e->cfg.theme);

        if (t >= 0) {
            e->theme_idx = (size_t)t;
            e->theme = theme_get((size_t)t);
        } else {
            snprintf(msg, sizeof msg, tr("unknown theme «%s»"), e->cfg.theme);
            config_error(&e->cfg, 0, msg);
        }
    }
    for (i = 0; i < e->cfg.nkeys; i++) {
        const KeyLine *kl = &e->cfg.keys[i];
        Key k;
        int cmd = -1;

        if (key_parse(kl->key, &k, msg, sizeof msg) < 0) {
            config_error(&e->cfg, kl->line, msg);
            continue;
        }
        if (strcmp(kl->cmd, "none") != 0) {
            cmd = command_by_id(kl->cmd);
            if (cmd < 0) {
                snprintf(msg, sizeof msg, tr("unknown command «%s»"), kl->cmd);
                config_error(&e->cfg, kl->line, msg);
                continue;
            }
        }
        keymap_bind(&e->km, k, cmd);
    }
    for (i = 0; i < e->ndocs; i++)
        apply_cfg(e, e->docs[i]);
    if (e->cfg.nerrors > 0)
        editor_set_err(e, 0, "config: %s%s", e->cfg.first_error,
                       e->cfg.nerrors > 1 ? tr(" (and other errors)") : "");
}

/* Marks the lines of d that differ from HEAD. Only for a document that matches its file on disk. */
static void git_refresh_doc(Editor *e, Doc *d)
{
    uint8_t *marks = NULL;
    struct stat st;
    size_t i;
    int r;

    if (e->git_off || e->cfg.git == 0 || !d->buf.path || d->buf.modified || d->scratch || d->hex ||
        d->img)
        return;
    if (stat(d->buf.path, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size > (20 << 20))
        return;
    r = git_file_marks(d->buf.path, d->buf.nlines, &marks);
    if (r < 0) {
        /* no git (or it failed): stop asking for this session */
        e->git_off = 1;
        r = 0;
    }
    for (i = 0; i < d->buf.nlines; i++)
        d->buf.lines[i].git = r == 1 ? marks[i] : GIT_NONE;
    d->gutter = r == 1;
    free(marks);
}

void editor_cmd_git(Editor *e)
{
    if (e->doc->buf.modified)
        editor_set_msg(e, MSG_TTL_MS, tr("Save the file to refresh the Git markers"));
    else {
        e->git_off = 0;
        git_refresh_doc(e, e->doc);
        relayout(e);
        editor_set_msg(e, MSG_TTL_MS, e->doc->gutter ? tr("Git markers refreshed")
                                                      : tr("The file is not in a Git repository"));
    }
}

/* Looks at the text for its indentation style (Doc.det). Returns whether it found one. */
static int detect_indent(Doc *d)
{
    int tabs = 0, width = 0;

    d->det.set = indent_detect(&d->buf, &tabs, &width);
    d->det.expand = !tabs;
    d->det.width = width;
    return d->det.set;
}

/* What the copy of the file of a document is: none or its own (REC_NONE); an orphan copy that
 * waits for the question (REC_ASK) or that the user left for later (REC_HOLD), which no copy of
 * this xted may replace; the file is open in another xted, which holds its lock (REC_BUSY). */
enum { REC_NONE = 0, REC_ASK, REC_HOLD, REC_BUSY };
static void rec_attach(Editor *e, Doc *d, int ask);
static void rec_detach(Doc *d, int drop);
static void rec_sync(Editor *e, Doc *d, int force);
static int rec_pending(const Editor *e);

static Doc *install_doc(Editor *e, Doc *d)
{
    if (!d->scratch && d->buf.nlines > 1)
        detect_indent(d);
    apply_cfg(e, d);
    git_refresh_doc(e, d);
    Doc *cur = e->doc;

    /* the empty buffer of the pane gives way to the file */
    if (is_blank_doc(cur) && (e->ndocs == 1 || doc_panes(e, cur) == 1)) {
        size_t i = doc_index(e, cur);

        e->docs[i] = d;
        e->layout.active->doc = d;
        e->layout.active->view = d->last;
        {
            Win *w[64];
            size_t n = layout_wins(&e->layout, w, 64), k;

            for (k = 0; k < n && k < 64; k++)
                if (w[k]->doc == cur) {
                    w[k]->doc = d;
                    w[k]->view = d->last;
                }
        }
        doc_free(cur);
        load_win(e, e->layout.active);
    } else {
        add_doc(e, d);
        show_doc(e, d);
    }
    return d;
}

Doc *editor_open_doc(Editor *e, const char *path, char *err, size_t errlen)
{
    size_t i;
    Doc *d;

    for (i = 0; i < e->ndocs; i++)
        if (e->docs[i]->buf.path && same_file(e->docs[i]->buf.path, path)) {
            show_doc(e, e->docs[i]);
            return e->docs[i];
        }
    if ((d = editor_img_take_peek(e, path)) != NULL || image_detect_file(path) != IMG_NONE) {
        /* an image: shown as such; one xted cannot show, as bytes */
        char why[256];

        if (!d) {
            d = doc_new();
            if (doc_load_image(d, path, why, sizeof why) < 0) {
                if (doc_load_hex(d, path, HEX_MEM_MAX, err, errlen) < 0) {
                    doc_free(d);
                    return NULL;
                }
                editor_set_err(e, MSG_TTL_MS, tr("«%s» is not shown as an image (%s): its bytes"),
                               doc_base_name(d), why);
            }
        }
        install_doc(e, d);
        recent_doc(e, d, NULL);
        rec_attach(e, d, 1);
        return d;
    }
    d = doc_new();
    if (doc_load(d, path, err, errlen) < 0) {
        doc_free(d);
        return NULL;
    }
    install_doc(e, d);
    note_doc(e, d);
    recent_doc(e, d, NULL);
    rec_attach(e, d, 1);
    return d;
}

/* An empty buffer with no name for a pane (a new pane, the one of a buffer closed): one that no
 * pane shows, else a new one, at position at of the tabs. */
static Doc *blank_doc(Editor *e, size_t at)
{
    size_t i;
    Doc *d;

    for (i = 0; i < e->ndocs; i++)
        if (is_blank_doc(e->docs[i]) && doc_panes(e, e->docs[i]) == 0)
            return e->docs[i];
    d = add_doc(e, doc_new());
    if (at < e->ndocs - 1) {
        memmove(&e->docs[at + 1], &e->docs[at], (e->ndocs - 1 - at) * sizeof *e->docs);
        e->docs[at] = d;
    }
    apply_cfg(e, d);
    return d;
}

void editor_add_doc(Editor *e, Doc *d, int show)
{
    if (show)
        install_doc(e, d);
    else
        add_doc(e, d);
    recent_doc(e, d, NULL);
    rec_attach(e, d, 1);
}

Doc *editor_open_fd(Editor *e, int fd, char *err, size_t errlen)
{
    Doc *d = doc_new();

    if (doc_load_fd(d, fd, err, errlen) < 0) {
        doc_free(d);
        return NULL;
    }
    d->buf.modified = 1;        /* there is no file behind it yet */
    install_doc(e, d);
    return d;
}

void editor_goto(Editor *e, size_t line, size_t col)
{
    Line *l;

    if (line == 0)
        line = 1;
    e->cy = line - 1 < e->buf->nlines ? line - 1 : e->buf->nlines - 1;
    l = cur_line(e);
    e->cx = utf8_byte_at_col(l->s, l->len, col > 0 ? col - 1 : 0, e->tabw);
    e->want_col = editor_cursor_col(e);
    e->sel_on = 0;
}

/* ---- viewport ---------------------------------------------------------- */

/* The top row that shows the last th rows of the text. */
static VPos last_top(const Buffer *b, int ww, int tabw, size_t th)
{
    VPos p;

    p.y = fold_head(b, b->nlines - 1);
    p.k = wrap_rows(&b->lines[p.y], ww, tabw) - 1;
    vpos_up(b, ww, tabw, &p, th > 0 ? th - 1 : 0);
    return p;
}

static int vpos_before(VPos a, VPos b)
{
    return a.y < b.y || (a.y == b.y && a.k < b.k);
}

/* ww: the width the lines are wrapped at, 0 for none. */
static void scroll_view(const Buffer *b, View *v, size_t th, size_t cw, int tabw, int ww)
{
    const Line *l = &b->lines[v->cy];
    size_t col = editor_view_col(b, v, tabw), w = 1;

    if (b->folded && v->rowoff < b->nlines && fold_head(b, v->rowoff) != v->rowoff) {
        v->rowoff = fold_head(b, v->rowoff);
        v->rowsub = 0;
    }
    if (ww > 0) {
        VPos top, cur;
        size_t rows = wrap_rows(&b->lines[v->rowoff], ww, tabw);

        top.y = v->rowoff;
        top.k = v->rowsub < rows ? v->rowsub : rows - 1;
        cur = vpos_of(b, ww, tabw, v->cy, v->cx);
        if (vpos_before(cur, top)) {
            top = cur;
        } else if (vpos_count(b, ww, tabw, top, cur, th) >= th) {
            top = cur;
            vpos_up(b, ww, tabw, &top, th - 1);
        }
        v->rowoff = top.y;
        v->rowsub = top.k;
        v->coloff = 0;
        return;
    }
    v->rowsub = 0;
    if (v->cy < v->rowoff)
        v->rowoff = v->cy;
    else if (fold_count(b, v->rowoff, v->cy) >= th)
        v->rowoff = fold_back(b, v->cy, th - 1);

    if (v->cx < l->len) {
        uint32_t cp;

        utf8_decode(l->s + v->cx, l->len - v->cx, &cp);
        w = (size_t)char_cols(cp, col, tabw);
        if (w == 0)
            w = 1;
    }
    if (w > cw)
        w = cw;
    if (col < v->coloff)
        v->coloff = col;
    if (col + w > v->coloff + cw)
        v->coloff = col + w - cw;
}

/* Keeps the cursor of the active pane on screen. */
static void scroll(Editor *e)
{
    View v;

    v.cy = e->cy;
    v.cx = e->cx;
    v.rowoff = e->rowoff;
    v.rowsub = e->rowsub;
    v.coloff = e->coloff;
    scroll_view(e->buf, &v, text_rows(e), text_cols(e), e->tabw, win_wrap_w(e->layout.active));
    e->rowoff = v.rowoff;
    e->rowsub = v.rowsub;
    e->coloff = v.coloff;
}

/* Everything the renderer needs to be true before it draws. */
/* A Markdown preview pane: made again when its source changed, the pane's width or the glyphs;
 * scrolled to the part the source's cursor is in, when the source is the pane being edited. */
static void md_refresh(Editor *e, Win *w)
{
    MdPreview *m = w->doc->md;
    Doc *src = m->src;
    int width = win_text_w(w), ascii = e->glyphs == GLYPHS_ASCII;
    size_t th = w->h >= 2 ? (size_t)w->h - 1 : 1;

    if (m->gen != src->buf.gen || m->width != width || m->glyphs != ascii || !m->st) {
        md_build(m, &src->buf, &w->doc->buf, width, ascii);
        m->gen = src->buf.gen;
        m->synced_y = (size_t)-1;
    }
    if (e->doc == src && w != e->layout.active && m->synced_y != e->cy) {
        size_t t = md_line_for(m, e->cy);

        w->view.cy = t;
        w->view.cx = 0;
        w->view.rowoff = t > th / 3 ? t - th / 3 : 0;
        if (w->view.rowoff + th > w->doc->buf.nlines)
            w->view.rowoff = w->doc->buf.nlines > th ? w->doc->buf.nlines - th : 0;
        m->synced_y = e->cy;
    }
}

static void theme_preview(Editor *e);

static void prepare_frame(Editor *e)
{
    Win *w[64];
    size_t n, i;

    /* a click, an undo or another document ends the selection mode */
    if (e->sel_mode && (e->doc != e->sm_doc || !e->sel_on))
        e->sel_mode = 0;
    theme_preview(e);       /* the wheel of the mouse moves in the list without a key */
    editor_ted_frame(e);    /* a colour being typed in the theme editor */
    relayout(e);
    if (e->tree_ready)
        tree_fit(&e->tree, (size_t)(e->rows - e->text_y - EDITOR_BOTTOM(e)));
    fold_reveal(e);
    scroll(e);
    editor_store_view(e);
    editor_hex_frame(e);
    editor_img_peek(e);
    editor_gfx_frame(e);
    n = layout_wins(&e->layout, w, 64);
    for (i = 0; i < n && i < 64; i++) {
        Doc *d = w[i]->doc;
        size_t th = w[i]->h >= 2 ? (size_t)w[i]->h - 1 : 1;

        if (d->md && d->md->src)
            md_refresh(e, w[i]);
        if (d->hex)
            editor_hex_scroll(w[i], w[i] == e->layout.active);
        if (d->img)
            editor_img_prepare(w[i], d, &w[i]->view);
        view_clamp(&d->buf, &w[i]->view);
        if (w[i] != e->layout.active)
            scroll_view(&d->buf, &w[i]->view, th, (size_t)win_text_w(w[i]), d->tabw,
                        win_wrap_w(w[i]));
        syn_update(d->syn, &d->buf, w[i]->view.rowoff + th);
    }
    /* a name the browser shortens: whole in the message row, once it is chosen */
    if (e->sidebar_on && e->sidebar_focus && e->tree_ready && e->tree.sel < e->tree.n) {
        if (e->tree_said != e->tree.sel + 1) {
            size_t was = e->tree_said;

            /* the name of the entry left goes away, not another message */
            if (was > 0 && was <= e->tree.n && strcmp(e->msg, e->tree.e[was - 1].name) == 0)
                e->msg[0] = '\0';
            e->tree_said = e->tree.sel + 1;
            if (render_tree_cut(e, e->tree.sel))
                editor_set_msg(e, MSG_TTL_MS, "%s", e->tree.e[e->tree.sel].name);
        }
    } else {
        e->tree_said = 0;
    }
    e->match_on = syn_match_bracket(e->doc->syn, e->buf, e->cy, e->cx,
                                    &e->by, &e->bx, &e->my, &e->mx);
    /* the call the cursor is in: its signature goes to the status bar */
    if (e->hint_doc != e->doc || e->hint_y != e->cy || e->hint_x != e->cx ||
        e->hint_gen != e->buf->gen) {
        e->hint_doc = e->doc;
        e->hint_y = e->cy;
        e->hint_x = e->cx;
        e->hint_gen = e->buf->gen;
        e->hint[0] = '\0';
        if (e->doc->autosuggest && !cur_multi(e) && !e->prompt_on) {
            if (!e->comp.sc)
                e->comp.sc = sym_cache_new();
            sym_budget(e->comp.sc, COMPLETE_SCAN_MS);
            if (!sym_call_hint(e->comp.sc, e->docs, e->ndocs, e->doc, e->cy, e->cx, e->hint,
                               sizeof e->hint, &e->hint_a, &e->hint_b))
                e->hint[0] = '\0';
        }
    }
    /* the definition the cursor is in: once per line, or after a change */
    if (e->scope_doc != e->doc || e->scope_y != e->cy || e->scope_gen != e->buf->gen) {
        e->scope_doc = e->doc;
        e->scope_y = e->cy;
        e->scope_gen = e->buf->gen;
        e->scope[0] = '\0';
        if (e->cfg.current_function != 0 && !e->doc->scratch && !e->doc->md) {
            if (!e->comp.sc)
                e->comp.sc = sym_cache_new();
            sym_budget(e->comp.sc, COMPLETE_SCAN_MS);
            sym_scope_at(e->comp.sc, e->doc, e->cy, e->scope, sizeof e->scope);
        }
    }
}

void editor_render_prepare(Editor *e)
{
    prepare_frame(e);
}

static void resize(Editor *e)
{
    term_size(&e->rows, &e->cols);
    e->gfx.cw = e->gfx.ch = e->gfx.sized = 0;   /* the font may have changed too */
    relayout(e);
    render_invalidate(e->render);
}

/* ---- events ------------------------------------------------------------ */

/* Renders when idle, then returns the next key. -1 when the terminal is
 * gone (e->quit is set). */
static void files_scan_stop(Editor *e);
static void files_scan_pump(Editor *e);

/* The files another xted handed over (xted --remote): opened as buffers, the last one shown;
 * not while a prompt or a question waits for its answer (they wait in the queue). */
static void open_remote(Editor *e)
{
    IpcFile *f;
    size_t n, i, ok = 0;
    char err[256];
    struct stat st;

    if (e->prompt_on || e->asking || !(f = ipc_take(&n)))
        return;
    buf_undo_close(e->buf);
    for (i = 0; i < n; i++) {
        if (stat(f[i].path, &st) == 0 && S_ISDIR(st.st_mode)) {
            editor_show_tree(e, f[i].path);
            ok++;
        } else if (editor_open_doc(e, f[i].path, err, sizeof err)) {
            if (f[i].line > 0) {
                editor_goto(e, f[i].line, f[i].col);
                editor_store_view(e);
            }
            e->sidebar_focus = 0;
            ok++;
        } else {
            editor_set_err(e, MSG_TTL_MS, "%s: %s", f[i].path, err);
        }
        free(f[i].path);
    }
    free(f);
    e->intro = 0;
    if (ok > 0)
        sys_attention();
    if (ok == 1 && e->doc->buf.path)
        editor_set_msg(e, MSG_TTL_MS, tr("«%s» opened from the desktop"), doc_base_name(e->doc));
    else if (ok > 1)
        editor_set_msg(e, MSG_TTL_MS, tr("%zu files opened from the desktop"), ok);
}

static int next_key(Editor *e, Key *k)
{
    if (editor_macro_next(e, k))
        return 0;
    for (;;) {
        open_remote(e);
        if (!term_has_input()) {
            int ev, timeout = -1;

            if (e->msg[0] && e->msg_until) {
                long left = e->msg_until - mono_ms();

                if (left <= 0) {
                    e->msg[0] = '\0';
                    e->msg_until = 0;
                } else {
                    timeout = (int)left;
                }
            }
            prepare_frame(e);
            render_frame(e->render, e);
            term_watch(run_fd(e) >= 0 ? run_fd(e) : ai_fd(e));
            /* the walk of the project for Ctrl+P ends with the list */
            if (e->fscan && (!e->picker.on || e->picker_kind != PK_FILES))
                files_scan_stop(e);
            /* a scan of the project cut short by the time limit goes on while the user waits */
            if ((e->comp.scanning || e->fscan) && (timeout < 0 || timeout > COMPLETE_IDLE_MS))
                timeout = COMPLETE_IDLE_MS;
            if (run_timeout(e) >= 0 && (timeout < 0 || run_timeout(e) < timeout))
                timeout = run_timeout(e);
            if (ai_timeout(e) >= 0 && (timeout < 0 || ai_timeout(e) < timeout))
                timeout = ai_timeout(e);
            if (editor_update_timeout(e) >= 0 &&
                (timeout < 0 || editor_update_timeout(e) < timeout))
                timeout = editor_update_timeout(e);
            /* the buffers with no file, and the copies of the files changed: written a little
             * after they change */
            if (e->unsaved_owner || rec_pending(e)) {
                long left;

                editor_unsaved_sync(e, 0);
                left = e->unsaved_at - mono_ms();
                if (timeout < 0 || left < timeout)
                    timeout = left > 0 ? (int)left : 0;
            }
            ev = term_wait(timeout);
            if (ev & TERM_EV_SERVER)
                ipc_serve();
            if (ev & TERM_EV_RESIZE)
                resize(e);
            if ((ev & TERM_EV_FD) || (!ev && run_timeout(e) >= 0))
                run_pump(e);
            if (e->ai.on && !(ev & TERM_EV_KEY))
                ai_pump(e);
            if (e->upd.on)
                editor_update_pump(e);
            if (!ev && e->fscan)
                files_scan_pump(e);
            if (!ev && e->comp.scanning)
                complete_resume(&e->comp, e->docs, e->ndocs, e->doc, e->cy, e->cx);
            if (!(ev & TERM_EV_KEY))
                continue;
        }
        term_read_key(k);
        if (k->code == KEY_REPLY) {
            size_t n;
            const char *s = term_reply_text(&n);

            editor_gfx_reply(e, s, n);
            continue;
        }
        if (k->code == KEY_EOF) {
            e->quit = 1;
            return -1;
        }
        if (k->code == KEY_MOUSE) {
            /* a click on a button of the message row is its key; its release is nothing */
            MouseEv ev = term_mouse_event();
            Key hk;

            /* a button of the key bar: its key; shown pressed until the button is let go */
            if (ev.y >= e->rows - EDITOR_BOTTOM(e) && ev.kind == MOUSE_PRESS && ev.button == 0 &&
                render_hint_key(ev.x, ev.y, &hk)) {
                *k = hk;
                render_hint_press(ev.x, ev.y, 1);
            } else if (ev.kind == MOUSE_RELEASE) {
                render_hint_press(0, 0, 0);     /* let go anywhere: no button is held */
                if (ev.y >= e->rows - EDITOR_BOTTOM(e))
                    k->code = KEY_NONE;
            }
        }
        if (k->code != KEY_NONE) {
            editor_macro_note(e, *k);
            return 0;
        }
    }
}

int editor_next_key(Editor *e, Key *k)
{
    return next_key(e, k);
}

/* ---- prompts ----------------------------------------------------------- */

/* Shows a question and waits for one of the letters in keys (case
 * insensitive). Returns it in lowercase, or 0 on Esc. */
static int ask(Editor *e, const char *question, const char *keys)
{
    editor_set_msg(e, 0, "%s", question);
    e->asking = keys;                   /* the answers as buttons */
    for (;;) {
        Key k;
        uint32_t c;

        if (next_key(e, &k) < 0) {
            e->asking = NULL;
            return 0;
        }
        if (k.code == KEY_ESC) {
            e->msg[0] = '\0';
            e->asking = NULL;
            return 0;
        }
        c = (k.code >= 'A' && k.code <= 'Z') ? k.code + 32 : k.code;
        /* the prompts name the answers in the language of the user (s/n in Italian, y/n in
         * English); the callers test for s and t, so y and a count as those */
        if (c == 'y' && strchr(keys, 's'))
            c = 's';
        else if (c == 'a' && strchr(keys, 't'))
            c = 't';
        if (c != 0 && c < 0x80 && strchr(keys, (int)c)) {
            e->msg[0] = '\0';
            e->asking = NULL;
            return (int)c;
        }
    }
}

int editor_field_key(Editor *e, char *s, size_t cap, size_t *len, size_t *back, Key k)
{
    size_t cur = *len - (*back < *len ? *back : *len);
    int r;

    if (k.code == KEY_PASTE) {
        size_t n;
        const char *t = term_paste_text(&n);

        r = le_insert(s, cap, len, &cur, t, n);
    } else if (keymap_find(&e->km, k) == command_by_id("paste") && k.code != KEY_ENTER) {
        const ClipEntry *c;

        edit_clip_sync(e);
        c = clip_get(&e->clip, 0);
        r = c ? le_insert(s, cap, len, &cur, c->text, c->n) : LE_MOVED;
    } else {
        r = le_key(s, cap, len, &cur, k);
    }
    *back = *len - cur;
    return r;
}

/* Single-line text input on the message row. Returns the length, 0 if
 * cancelled. */
static size_t prompt(Editor *e, const char *label, const char *init, char *out, size_t outsz)
{
    int ok = 0;
    size_t hi = e->prompt_nhist;        /* the entry of the history shown: none */

    e->prompt_on = 1;
    snprintf(e->prompt_label, sizeof e->prompt_label, "%s", label);
    snprintf(e->prompt_text, sizeof e->prompt_text, "%s", init ? init : "");
    e->prompt_len = strlen(e->prompt_text);
    e->prompt_back = 0;

    for (;;) {
        Key k;

        if (next_key(e, &k) < 0)
            break;
        if (k.code == KEY_ENTER) {
            if (e->prompt_len) {
                ok = 1;
                break;
            }
        } else if (k.code == KEY_ESC) {
            break;
        } else if (k.code == KEY_TAB && !k.mods && e->prompt_browse) {
            char path[sizeof e->prompt_text];

            snprintf(path, sizeof path, "%s", e->prompt_text);
            if (editor_save_browse(e, path, sizeof path)) {
                snprintf(e->prompt_text, sizeof e->prompt_text, "%s", path);
                e->prompt_len = strlen(e->prompt_text);
                e->prompt_back = 0;
            }
        } else if ((k.code == KEY_UP || k.code == KEY_DOWN) && e->prompt_hist && !k.mods) {
            if (k.code == KEY_UP && hi > 0)
                hi--;
            else if (k.code == KEY_DOWN && hi < e->prompt_nhist)
                hi++;
            snprintf(e->prompt_text, sizeof e->prompt_text, "%s",
                     hi < e->prompt_nhist ? e->prompt_hist[hi] : "");
            e->prompt_len = strlen(e->prompt_text);
            e->prompt_back = 0;
        } else {
            editor_field_key(e, e->prompt_text, sizeof e->prompt_text, &e->prompt_len,
                             &e->prompt_back, k);
        }
    }
    e->prompt_on = 0;
    if (!ok)
        return 0;
    snprintf(out, outsz, "%s", e->prompt_text);
    return e->prompt_len;
}

size_t editor_prompt(Editor *e, const char *label, const char *init, char *out, size_t outsz)
{
    return prompt(e, label, init, out, outsz);
}

/* ---- movement ---------------------------------------------------------- */

/* Called before a movement key: Shift starts or extends the selection,
 * anything else drops it. */
static void sel_begin(Editor *e, int shift)
{
    if (!shift) {
        e->sel_on = 0;
    } else if (!edit_sel_active(e)) {
        e->sel_on = 1;
        e->ay = e->cy;
        e->ax = e->cx;
    }
}

static void move_left(Editor *e)
{
    if (e->cx > 0) {
        Line *l = cur_line(e);

        e->cx = grapheme_prev(l->s, l->len, e->cx);
    } else if (e->cy > 0) {
        e->cy = fold_prev(e->buf, e->cy);
        e->cx = cur_line(e)->len;
    }
}

static void move_right(Editor *e)
{
    Line *l = cur_line(e);

    if (e->cx < l->len) {
        e->cx = grapheme_next(l->s, l->len, e->cx);
    } else if (fold_next(e->buf, e->cy) < e->buf->nlines) {
        e->cy = fold_next(e->buf, e->cy);
        e->cx = 0;
    }
}

static void move_vertical(Editor *e, long delta)
{
    Line *l;
    int ww = win_wrap_w(e->layout.active);

    if (ww > 0) {
        /* by rows of the screen, at the same column of the row */
        VPos p = vpos_of(e->buf, ww, e->tabw, e->cy, e->cx);
        WrapSeg g;

        if (delta > 0)
            vpos_down(e->buf, ww, e->tabw, &p, (size_t)delta);
        else if (delta < 0)
            vpos_up(e->buf, ww, e->tabw, &p, (size_t)-delta);
        e->cy = p.y;
        l = cur_line(e);
        wrap_nth(l, ww, e->tabw, p.k, &g);
        e->cx = wrap_byte(l, e->tabw, &g, e->want_col);
        return;
    }
    if (delta > 0)
        e->cy = fold_advance(e->buf, e->cy, (size_t)delta);
    else if (delta < 0)
        e->cy = fold_back(e->buf, e->cy, (size_t)-delta);
    l = cur_line(e);
    e->cx = utf8_byte_at_col(l->s, l->len, e->want_col, e->tabw);
}

static void move_page(Editor *e, int down)
{
    size_t th = text_rows(e), page = th > 1 ? th - 1 : 1;
    size_t maxoff = fold_back(e->buf, fold_head(e->buf, e->buf->nlines - 1), th - 1);
    int ww = win_wrap_w(e->layout.active);

    if (ww > 0) {
        VPos top, max = last_top(e->buf, ww, e->tabw, th);

        top.y = e->rowoff;
        top.k = e->rowsub;
        if (down) {
            vpos_down(e->buf, ww, e->tabw, &top, page);
            if (vpos_before(max, top))
                top = max;
        } else {
            vpos_up(e->buf, ww, e->tabw, &top, page);
        }
        e->rowoff = top.y;
        e->rowsub = top.k;
        move_vertical(e, down ? (long)page : -(long)page);
        return;
    }

    if (down) {
        e->rowoff = fold_advance(e->buf, e->rowoff, page);
        if (e->rowoff > maxoff)
            e->rowoff = maxoff;
        move_vertical(e, (long)page);
    } else {
        e->rowoff = fold_back(e->buf, e->rowoff, page);
        move_vertical(e, -(long)page);
    }
}

/* Smart home: first non-blank character, then column 0 on the next press. */
static void move_home(Editor *e)
{
    Line *l = cur_line(e);
    size_t fnb = 0;

    while (fnb < l->len && (l->s[fnb] == ' ' || l->s[fnb] == '\t'))
        fnb++;
    e->cx = (e->cx == fnb) ? 0 : fnb;
}

static int word_at(const Line *l, size_t i)
{
    uint32_t cp;

    utf8_decode(l->s + i, l->len - i, &cp);
    return cp_is_word(cp);
}

static void move_word_right(Editor *e)
{
    Line *l = cur_line(e);
    size_t i = e->cx;

    if (i >= l->len) {
        if (fold_next(e->buf, e->cy) < e->buf->nlines) {
            e->cy = fold_next(e->buf, e->cy);
            e->cx = 0;
        }
        return;
    }
    while (i < l->len && !word_at(l, i))
        i = utf8_next(l->s, l->len, i);
    while (i < l->len && word_at(l, i))
        i = utf8_next(l->s, l->len, i);
    e->cx = i;
}

static void move_word_left(Editor *e)
{
    Line *l = cur_line(e);
    size_t i = e->cx;

    if (i == 0) {
        if (e->cy > 0) {
            e->cy = fold_prev(e->buf, e->cy);
            e->cx = cur_line(e)->len;
        }
        return;
    }
    while (i > 0 && !word_at(l, utf8_prev(l->s, i)))
        i = utf8_prev(l->s, i);
    while (i > 0 && word_at(l, utf8_prev(l->s, i)))
        i = utf8_prev(l->s, i);
    e->cx = i;
}

/* ---- file commands ----------------------------------------------------- */

/* Asks what to do about a file that changed on disk. Returns 1 if the
 * document was reloaded. */
static int on_disk_change(Editor *e, Doc *d)
{
    int st = doc_disk_changed(d);
    char err[256], q[300];
    int c;

    if (st == DISK_SAME)
        return 0;
    if (st == DISK_MISSING) {
        d->disk_known = 0;
        editor_set_err(e, MSG_TTL_MS, tr("«%s» no longer exists on disk"), doc_base_name(d));
        return 0;
    }
    snprintf(q, sizeof q, tr("«%s» changed on disk%s. Reload? (r = reload, i = ignore)"),
             doc_base_name(d), d->buf.modified ? tr(" and you have unsaved changes") : "");
    c = ask(e, q, "ri");
    if (c == 'r') {
        if (doc_reload(d, err, sizeof err) < 0) {
            editor_set_err(e, MSG_TTL_MS, tr("Reload failed: %s"), err);
            return 0;
        }
        view_clamp(&d->buf, &e->layout.active->view);
        load_win(e, e->layout.active);
        editor_set_msg(e, MSG_TTL_MS, tr("Reloaded from disk"));
        return 1;
    }
    doc_accept_disk(d);
    return 0;
}

/* ---- JSON ------------------------------------------------------------- */

static int is_json(const Doc *d)
{
    return d->syn && strcmp(syn_name(d->syn), "JSON") == 0;
}

/* A comma before } or ] is accepted in JSONC, JSON5 and the files that are read that way:
 * tsconfig.json, jsconfig.json, VS Code's settings (.vscode/), devcontainer.json. */
static int json_lenient(const Doc *d)
{
    const char *p = d->buf.path, *base, *dot;

    if (!p)
        return 0;
    base = strrchr(p, '/');
    base = base ? base + 1 : p;
    dot = strrchr(base, '.');
    return (dot && (strcmp(dot, ".jsonc") == 0 || strcmp(dot, ".json5") == 0)) ||
           strncmp(base, "tsconfig", 8) == 0 || strncmp(base, "jsconfig", 8) == 0 ||
           strstr(p, "/.vscode/") != NULL || strcmp(base, "devcontainer.json") == 0 ||
           strcmp(base, ".devcontainer.json") == 0;
}

static char *doc_text(const Doc *d, size_t *n)
{
    const Buffer *b = &d->buf;

    return buf_get_range(b, 0, 0, b->nlines - 1, b->lines[b->nlines - 1].len, n);
}

/* "JSON: line 12, column 5: a comma is missing" in out; the cursor goes there with go. */
static void json_error(Editor *e, const JsonErr *je, int go, char *out, size_t n)
{
    snprintf(out, n, tr("JSON: line %zu, column %zu: %s"), je->line + 1, je->col + 1,
             tr(json_err_text(je->code)));
    if (go && je->line < e->buf->nlines) {
        e->cy = je->line;
        e->cx = je->col <= e->buf->lines[e->cy].len ? je->col : e->buf->lines[e->cy].len;
        e->want_col = editor_cursor_col(e);
    }
}

static void remove_doc(Editor *e, Doc *d);
static void jump_forget(Editor *e, const Doc *d);

/* The preview document of src: the one there is, or a new one. */
static Doc *preview_doc(Editor *e, Doc *src)
{
    Doc *pd;
    const char *base;
    char title[300];
    size_t k;

    for (k = 0; k < e->ndocs; k++)
        if (e->docs[k]->md && e->docs[k]->md->src == src)
            return e->docs[k];
    pd = doc_new();
    pd->scratch = 1;
    pd->readonly = 1;
    pd->tabw = src->tabw;
    base = src->buf.path ? strrchr(src->buf.path, '/') : NULL;
    base = base ? base + 1 : src->buf.path ? src->buf.path : src->title ? src->title : "";
    snprintf(title, sizeof title, "[%s] %s", tr("Preview"), base);
    pd->title = xstrdup(title);
    pd->md = xmalloc(sizeof *pd->md);
    memset(pd->md, 0, sizeof *pd->md);
    pd->md->src = src;
    pd->md->synced_y = (size_t)-1;
    add_doc(e, pd);
    return pd;
}

void editor_md_viewer(Editor *e, Doc *src)
{
    Doc *pd = preview_doc(e, src);

    e->viewer = 1;
    e->intro = 0;
    editor_store_view(e);
    e->layout.active->doc = pd;
    memset(&e->layout.active->view, 0, sizeof e->layout.active->view);
    load_win(e, e->layout.active);
    relayout(e);
}

void editor_md_print(Editor *e, const Buffer *src, int width, int styled, SBuf *out)
{
    MdPreview m;
    Buffer b;

    memset(&m, 0, sizeof m);
    buf_init(&b);
    md_build(&m, src, &b, width, e->glyphs == GLYPHS_ASCII);
    render_md_print(out, e, &m, &b, styled);
    md_free(&m);
    buf_free(&b);
}

Doc *editor_view_load(Editor *e, const char *arg, const char *lang, char *err, size_t n)
{
    Doc *d = doc_new();
    int in = strcmp(arg, "-") == 0, r;
    Syntax *syn = NULL;

    if (lang && !(syn = syn_by_name(lang)) && strcmp(lang, "text") != 0 &&
        strcmp(lang, "Text") != 0) {
        snprintf(err, n, tr("unknown language: %s"), lang);
        doc_free(d);
        return NULL;
    }
    /* an image (not with --lang): its pixels; one xted cannot read, as text */
    if (!lang && !in && image_detect_file(arg) != IMG_NONE &&
        doc_load_image(d, arg, err, n) == 0) {
        apply_cfg(e, d);
        return d;
    }
    if (!lang && in) {
        SBuf b = SBUF_INIT;
        char chunk[65536];
        ssize_t got;
        ImgDoc *g;

        while ((got = read(STDIN_FILENO, chunk, sizeof chunk)) > 0 && b.len <= IMG_FILE_MAX)
            sbuf_add(&b, chunk, (size_t)got);
        g = xmalloc(sizeof *g);
        memset(g, 0, sizeof *g);
        if (image_detect((const unsigned char *)b.p, b.len) != IMG_NONE &&
            image_decode(&g->im, (const unsigned char *)b.p, b.len, err, n) == 0) {
            g->checker = 1;
            g->fsize = (long long)b.len;
            g->rawn = b.len;
            g->raw = (unsigned char *)sbuf_steal(&b);
            d->img = g;
            d->readonly = 1;
            apply_cfg(e, d);
            return d;
        }
        free(g);
        r = buf_load_mem(&d->buf, b.p ? b.p : "", b.len);
        sbuf_free(&b);
        if (r == 0) {
            d->disk_known = 0;
            doc_set_syntax(d, syn_detect(&d->buf));
        }
    } else {
        r = in ? doc_load_fd(d, STDIN_FILENO, err, n) : doc_load(d, arg, err, n);
    }
    if (r == 0 && !in && d->buf.is_new) {
        snprintf(err, n, "%s", strerror(ENOENT));
        r = -1;
    }
    if (r < 0) {
        syn_free(syn);
        doc_free(d);
        return NULL;
    }
    if (lang)
        doc_set_syntax(d, syn);
    else if (in && !d->syn)
        doc_set_syntax(d, syn_by_name("Markdown"));     /* no name to tell: as before */
    if (d->buf.nlines > 1)
        detect_indent(d);
    apply_cfg(e, d);
    d->readonly = 1;
    return d;
}

int editor_view_md(const Doc *d, const char *lang)
{
    return !lang && d->syn && strcmp(syn_name(d->syn), "Markdown") == 0;
}

void editor_view_print(Editor *e, Doc *d, const char *lang, int width, int styled, SBuf *out)
{
    if (d->img)
        editor_img_print(e, d, width, styled, out);
    else if (editor_view_md(d, lang))
        editor_md_print(e, &d->buf, width, styled, out);
    else
        render_src_print(out, e, d, styled);
}

void editor_viewer(Editor *e, Doc *d, const char *lang)
{
    e->viewer = 1;
    install_doc(e, d);
    if (editor_view_md(d, lang)) {
        editor_md_viewer(e, d);
        return;
    }
    e->intro = 0;
    relayout(e);
}

/* Opens the rendered preview of the Markdown document beside it, or closes it. */
void editor_cmd_md_preview(Editor *e)
{
    Win *w[64], *old = e->layout.active, *nw;
    size_t n = layout_wins(&e->layout, w, 64), k;
    Doc *src = e->doc, *pd = NULL;

    if (src->md) {
        /* in the preview itself: its pane goes, and the preview with it (it is no buffer) */
        if (layout_count(&e->layout) > 1) {
            layout_close(&e->layout, old);
            load_win(e, e->layout.active);
            remove_doc(e, src);
            relayout(e);
        }
        return;
    }
    if (!src->syn || strcmp(syn_name(src->syn), "Markdown") != 0) {
        editor_set_msg(e, MSG_TTL_MS, "%s", tr("Not a Markdown document"));
        return;
    }
    for (k = 0; k < n && k < 64; k++)
        if (w[k]->doc->md && w[k]->doc->md->src == src) {
            Doc *p = w[k]->doc;

            editor_store_view(e);
            layout_close(&e->layout, w[k]);
            load_win(e, e->layout.active);
            remove_doc(e, p);
            relayout(e);
            return;
        }
    pd = preview_doc(e, src);
    if (editor_split(e, 1) < 0) {
        editor_set_msg(e, MSG_TTL_MS, "%s", tr("Not enough room to split"));
        return;
    }
    /* the new pane, on the right, shows the preview; the source keeps the focus */
    nw = e->layout.active;
    load_win(e, old);
    nw->doc = pd;
    memset(&nw->view, 0, sizeof nw->view);
    pd->md->gen = 0;
    pd->md->synced_y = (size_t)-1;
    relayout(e);
}

/* ---- Git: blame and the comparison with HEAD ------------------------------------ */

static void git_report(Editor *e, int r, const Doc *d, const char *err)
{
    if (r == 0)
        editor_set_msg(e, MSG_TTL_MS, tr("«%s» is not tracked by Git"), doc_base_name(d));
    else if (r == -1)
        editor_set_err(e, MSG_TTL_MS, "%s", tr("Git cannot be run: is it installed?"));
    else
        editor_set_err(e, MSG_TTL_MS, tr("Git: %s"), err);
}

void editor_cmd_git_blame(Editor *e)
{
    Doc *d = e->doc;
    GitBlame b;
    char err[256], date[32], *t;
    size_t n, y = e->cy;
    long dy;
    int r;

    if (d->diff_src) {
        /* in the comparison: the line of the file it stands for */
        t = doc_text(d, &n);
        dy = git_diff_line(t, n, e->cy);
        free(t);
        d = d->diff_src;
        if (dy < 0 || (size_t)dy >= d->buf.nlines) {
            editor_set_msg(e, MSG_TTL_MS, "%s", tr("Not a line of the file"));
            return;
        }
        y = (size_t)dy;
    }
    if (!d->buf.path || d->scratch) {
        editor_set_msg(e, MSG_TTL_MS, "%s", tr("The buffer has no file"));
        return;
    }
    if (y > 0 && y + 1 == d->buf.nlines && d->buf.lines[y].len == 0) {
        editor_set_msg(e, MSG_TTL_MS, "%s", tr("This line is after the end of the file"));
        return;
    }
    t = doc_text(d, &n);
    r = git_blame_line(d->buf.path, t, n, y + 1, &b, err, sizeof err);
    free(t);
    if (r != 1)
        git_report(e, r, d, err);
    else if (b.uncommitted)
        editor_set_msg(e, MSG_TTL_MS, tr("Line %zu: not committed yet"), y + 1);
    else {
        git_blame_date(&b, date, sizeof date);
        editor_set_msg(e, MSG_TTL_MS * 2, "%.7s  %s  %s  %s", b.hash, b.author, date, b.summary);
    }
}

/* The comparison of src with HEAD, if one is open. */
static Doc *diff_doc_of(Editor *e, const Doc *src)
{
    size_t k;

    for (k = 0; k < e->ndocs; k++)
        if (e->docs[k]->diff_src == src)
            return e->docs[k];
    return NULL;
}

/* Fills pd with the comparison of its document with HEAD. Returns like git_diff_head. */
static int diff_fill(Editor *e, Doc *pd, char *err, size_t ecap)
{
    Doc *src = pd->diff_src;
    Buffer *b = &pd->buf;
    SBuf out = SBUF_INIT;
    size_t n, oy = 0, ox = 0, k, nw;
    char *t = doc_text(src, &n);
    Win *w[64];
    int r = git_diff_head(src->buf.path, t, n, doc_base_name(src), &out, err, ecap);

    free(t);
    if (r == 1) {
        editor_store_view(e);
        if (b->nlines > 1 || b->lines[0].len > 0)
            buf_delete_range(b, 0, 0, b->nlines - 1, b->lines[b->nlines - 1].len);
        if (out.len > 0 && out.p[out.len - 1] == '\n')
            out.len--;
        buf_insert_text(b, &oy, &ox, out.p ? out.p : "", out.len);
        undo_free(&b->undo);
        b->modified = 0;
        nw = layout_wins(&e->layout, w, 64);
        for (k = 0; k < nw && k < 64; k++)
            if (w[k]->doc == pd)
                view_clamp(b, &w[k]->view);
        view_clamp(b, &pd->last);
        load_win(e, e->layout.active);
    }
    sbuf_free(&out);
    return r;
}

/* After a save: the comparison of d, if open, shows the new text. */
static void diff_after_save(Editor *e, Doc *d)
{
    Doc *pd = diff_doc_of(e, d);
    char err[256];

    if (pd)
        diff_fill(e, pd, err, sizeof err);
}

/* Shows the differences of the document (or of the one the comparison is of) from HEAD in a
 * pane below, which gets the focus; the same command again brings it up to date. */
void editor_cmd_git_diff(Editor *e)
{
    Doc *src = e->doc->diff_src ? e->doc->diff_src : e->doc, *pd;
    Win *w[64];
    char err[256], title[300];
    size_t n, k, add = 0, del = 0;
    int r, fresh = 0;

    if (!src->buf.path || src->scratch) {
        editor_set_msg(e, MSG_TTL_MS, "%s", tr("The buffer has no file"));
        return;
    }
    pd = diff_doc_of(e, src);
    if (!pd) {
        pd = doc_new();
        pd->scratch = 1;
        pd->readonly = 1;
        pd->tabw = src->tabw;
        pd->diff_src = src;
        pd->syn = syn_by_name("Diff");
        snprintf(title, sizeof title, "[Diff] %s", doc_base_name(src));
        pd->title = xstrdup(title);
        add_doc(e, pd);
        fresh = 1;
    }
    r = diff_fill(e, pd, err, sizeof err);
    if (r != 1 || (fresh && pd->buf.nlines == 1 && pd->buf.lines[0].len == 0)) {
        if (fresh)
            remove_doc(e, pd);
        if (r != 1)
            git_report(e, r, src, err);
        else
            editor_set_msg(e, MSG_TTL_MS, "%s", tr("No difference from the last commit"));
        return;
    }
    for (k = 2; k < pd->buf.nlines; k++) {
        const Line *l = &pd->buf.lines[k];

        add += l->len > 0 && l->s[0] == '+';
        del += l->len > 0 && l->s[0] == '-';
    }
    n = layout_wins(&e->layout, w, 64);
    for (k = 0; k < n && k < 64; k++)
        if (w[k]->doc == pd)
            break;
    if (k < n && k < 64) {
        if (w[k] != e->layout.active)
            editor_focus(e, w[k]);
    } else {
        editor_split_at(e, 0, 50);      /* no room: it is shown in this pane */
        editor_activate(e, pd);
        relayout(e);
    }
    if (add + del == 0)
        editor_set_msg(e, MSG_TTL_MS, "%s", tr("No difference from the last commit"));
    else
        editor_set_msg(e, MSG_TTL_MS, tr("%zu lines added, %zu removed since the last commit "
                                         "(Enter goes to the line)"), add, del);
}

int editor_diff_enter(Editor *e)
{
    Doc *pd = e->doc, *src = pd->diff_src;
    Win *w[64], *target = NULL;
    size_t n, k;
    char *t;
    long y;

    if (!src)
        return 0;
    t = doc_text(pd, &n);
    y = git_diff_line(t, n, e->cy);
    free(t);
    if (y < 0) {
        editor_set_msg(e, MSG_TTL_MS, "%s", tr("Not a line of the file"));
        return 1;
    }
    /* a pane with the file, else another pane, else this one */
    n = layout_wins(&e->layout, w, 64);
    for (k = 0; k < n && k < 64; k++)
        if (w[k]->doc == src)
            target = w[k];
    for (k = 0; !target && k < n && k < 64; k++)
        if (w[k] != e->layout.active)
            target = w[k];
    if (target)
        editor_focus(e, target);
    editor_activate(e, src);
    editor_jump_mark(e);
    editor_goto(e, (size_t)y + 1, 1);
    fold_reveal(e);
    return 1;
}

void editor_cmd_json_check(Editor *e)
{
    size_t n;
    char *t, msg[200];
    JsonErr je;

    if (!is_json(e->doc)) {
        editor_set_msg(e, MSG_TTL_MS, "%s", tr("Not a JSON document"));
        return;
    }
    t = doc_text(e->doc, &n);
    if (json_check(t, n, json_lenient(e->doc), &je) == 0) {
        editor_set_msg(e, MSG_TTL_MS, "%s", tr("JSON: valid"));
    } else {
        json_error(e, &je, 1, msg, sizeof msg);
        editor_set_err(e, MSG_TTL_MS, "%s", msg);
    }
    free(t);
}

/* The whole document written again: indented with its own indentation, or on one line. */
static void json_rewrite(Editor *e, int compact)
{
    size_t n, y = 0, x = 0, cy = e->cy;
    char *t, msg[200], ind[17];
    JsonErr je;
    SBuf o = SBUF_INIT;
    int r, w = e->doc->indent_w > 0 && e->doc->indent_w <= 16 ? e->doc->indent_w : 4;
    Buffer *b = e->buf;

    if (e->doc->readonly)
        return;
    if (!is_json(e->doc)) {
        editor_set_msg(e, MSG_TTL_MS, "%s", tr("Not a JSON document"));
        return;
    }
    if (e->doc->expand_tab) {
        memset(ind, ' ', (size_t)w);
        ind[w] = '\0';
    } else {
        snprintf(ind, sizeof ind, "\t");
    }
    t = doc_text(e->doc, &n);
    r = json_format(t, n, json_lenient(e->doc), compact ? NULL : ind, &o, &je);
    free(t);
    if (r < 0) {
        json_error(e, &je, 1, msg, sizeof msg);
        editor_set_err(e, MSG_TTL_MS, "%s", msg);
        sbuf_free(&o);
        return;
    }
    if (r > 0) {
        editor_set_err(e, MSG_TTL_MS, "%s", tr("JSON with comments: not rewritten, they would be lost"));
        sbuf_free(&o);
        return;
    }
    /* one step of undo */
    buf_undo_begin(b, e->cy, e->cx);
    buf_delete_range(b, 0, 0, b->nlines - 1, b->lines[b->nlines - 1].len);
    buf_insert_text(b, &y, &x, o.p ? o.p : "", o.len);
    buf_undo_close(b);
    sbuf_free(&o);
    e->cy = cy < b->nlines ? cy : b->nlines - 1;
    e->cx = 0;
    e->want_col = 0;
    editor_set_msg(e, MSG_TTL_MS, tr("JSON: %zu lines"), b->nlines);
}

void editor_cmd_json_format(Editor *e)
{
    json_rewrite(e, 0);
}

void editor_cmd_json_compact(Editor *e)
{
    json_rewrite(e, 1);
}

/* ---- formatting (format.h) ---------------------------------------------- */

/* Line and byte of offset off in text t. */
static void off_pos(const char *t, size_t off, size_t *y, size_t *x)
{
    size_t i, ls = 0;

    *y = 0;
    for (i = 0; i < off; i++)
        if (t[i] == '\n') {
            (*y)++;
            ls = i + 1;
        }
    *x = off - ls;
}

/* Puts nt in d in place of old (its text), changing only the part between what they share at
 * the start and at the end, in one undo group; the cursors stay on their line and column. */
static int replace_text(Editor *e, Doc *d, const char *old, size_t on, const char *nt, size_t nn)
{
    Buffer *b = &d->buf;
    size_t p = 0, s = 0, y0, x0, y1, x1, y, x, i, nw;
    Win *w[64];

    while (p < on && p < nn && old[p] == nt[p])
        p++;
    if (p == on && p == nn)
        return 0;
    while (s < on - p && s < nn - p && old[on - 1 - s] == nt[nn - 1 - s])
        s++;
    off_pos(old, p, &y0, &x0);
    off_pos(old, on - s, &y1, &x1);
    buf_undo_begin(b, d == e->doc ? e->cy : 0, d == e->doc ? e->cx : 0);
    buf_delete_range(b, y0, x0, y1, x1);
    y = y0;
    x = x0;
    if (nn - p - s > 0)
        buf_insert_text(b, &y, &x, nt + p, nn - p - s);
    buf_undo_close(b);
    nw = layout_wins(&e->layout, w, 64);
    for (i = 0; i < nw && i < 64; i++)
        if (w[i]->doc == d)
            view_clamp(b, &w[i]->view);
    if (d == e->doc) {
        View v;

        cur_clear(e);
        v.cy = e->cy;
        v.cx = e->cx;
        v.sel_on = 0;
        v.rowoff = e->rowoff;
        view_clamp(b, &v);
        e->cy = v.cy;
        e->cx = v.cx;
        e->rowoff = v.rowoff;
        e->sel_on = 0;
        e->want_col = editor_cursor_col(e);
    }
    return 1;
}

/* Runs the formatter of d (for the file path) and puts what it gives in d. 1 if the text
 * changed, 0 if it was already so, -1 if d has no formatter, -2 if it failed (why in msg). name
 * gets the program and, for "auto", the file that chose it. */
static int format_doc(Editor *e, Doc *d, const char *path, char *name, size_t ncap, char *msg,
                      size_t mcap)
{
    FmtCmd c;
    SBuf out = SBUF_INIT;
    size_t n, k = 0, i;
    char *t, err[200];
    int r, nl = 0;

    name[0] = msg[0] = '\0';
    if (d->scratch || !fmt_choose(d->format, syn_name(d->syn), path, e->root, &c))
        return -1;
    if (c.why[0])
        snprintf(name, ncap, tr("%s (from %s)"), c.name, c.why);
    else
        snprintf(name, ncap, "%s", c.name);
    t = doc_text(d, &n);
    if (d->buf.final_newline) {
        t = xrealloc(t, n + 1);
        t[n++] = '\n';
    }
    r = fmt_run(&c, path, t, n, &out, err, sizeof err);
    if (d->buf.final_newline)
        n--;
    if (r == FMT_MISSING)
        snprintf(msg, mcap, tr("%s is not installed"), c.name);
    else if (r == FMT_TIMEOUT)
        snprintf(msg, mcap, tr("%s took more than %d s"), c.name, FMT_TIMEOUT_MS / 1000);
    else if (r == FMT_FAILED && err[0])
        snprintf(msg, mcap, "%s: %s", c.name, err);
    else if (r == FMT_FAILED)
        snprintf(msg, mcap, tr("%s exited with an error"), c.name);
    else if (r != FMT_OK)
        snprintf(msg, mcap, tr("cannot run %s"), c.name);
    if (r != FMT_OK) {
        free(t);
        sbuf_free(&out);
        return -2;
    }
    /* the line ends come back as the buffer keeps them: LF, with the final newline a flag */
    for (i = 0; i < out.len; i++)
        if (!(out.p[i] == '\r' && i + 1 < out.len && out.p[i + 1] == '\n'))
            out.p[k++] = out.p[i];
    out.len = k;
    if (out.len > 0 && out.p[out.len - 1] == '\n') {
        out.len--;
        nl = 1;
    }
    r = replace_text(e, d, t, n, out.p ? out.p : "", out.len);
    if (nl != d->buf.final_newline) {
        d->buf.final_newline = nl;
        d->buf.modified = 1;
        r = 1;
    }
    free(t);
    sbuf_free(&out);
    return r;
}

void editor_cmd_format(Editor *e)
{
    char name[256], msg[300];
    int r;

    buf_undo_close(e->buf);
    if (!e->doc->buf.path || e->doc->scratch) {
        editor_set_msg(e, MSG_TTL_MS, "%s",
                       tr("The formatter needs the file's name: save it first"));
        return;
    }
    r = format_doc(e, e->doc, e->doc->buf.path, name, sizeof name, msg, sizeof msg);
    if (r == -1)
        editor_formatter_ask(e);            /* none: one is chosen, then it formats */
    else if (r == -2)
        editor_set_err(e, MSG_TTL_MS, tr("Formatting failed: %s"), msg);
    else if (r == 1)
        editor_set_msg(e, MSG_TTL_MS, tr("Formatted with %s"), name);
    else
        editor_set_msg(e, MSG_TTL_MS, tr("Already formatted (%s)"), name);
}

static int save_doc_as(Editor *e, Doc *d, int force_prompt);

/* Before saving d: if its encoding cannot write some character, asks to save it in UTF-8.
 * -1 if the save is cancelled. */
static int enc_ready(Editor *e, Doc *d)
{
    size_t y, x;
    char q[400];

    if (buf_enc_check(&d->buf, &y, &x))
        return 0;
    snprintf(q, sizeof q, tr("Line %zu: a character not in %s. Save in UTF-8? (y = yes, n = no)"),
             y + 1, buf_enc_name(d->buf.enc));
    if (ask(e, q, "sn") != 's') {
        editor_set_msg(e, MSG_TTL_MS, tr("Save cancelled"));
        return -1;
    }
    d->buf.enc = ENC_UTF8;
    d->enc_force = ENC_AUTO;
    return 0;
}

void editor_cmd_save_no_format(Editor *e)
{
    buf_undo_close(e->buf);
    e->skip_format = 1;
    save_doc_as(e, e->doc, 0);
    e->skip_format = 0;
}

static int save_doc_as(Editor *e, Doc *d, int force_prompt)
{
    char name[sizeof e->prompt_text], err[256], fname[256], fmsg[300];
    const char *target = NULL;
    long n;
    int was_new, fr = 0;

    if (!d->buf.path || force_prompt) {
        size_t got;

        e->prompt_browse = 1;
        got = prompt(e, tr("Save as: "), d->buf.path, name, sizeof name);
        e->prompt_browse = 0;
        if (got == 0) {
            editor_set_msg(e, MSG_TTL_MS, tr("Save cancelled"));
            return -1;
        }
        target = name;
        if (d->buf.path && strcmp(name, d->buf.path) == 0)
            target = NULL;
        else if (access(name, F_OK) == 0) {
            int c = ask(e, tr("The file already exists. Overwrite? (y = yes, n = no)"), "sn");

            if (c != 's') {
                editor_set_msg(e, MSG_TTL_MS, tr("Save cancelled"));
                return -1;
            }
        }
    } else if (doc_disk_changed(d) == DISK_CHANGED) {
        int c = ask(e, tr("The file changed on disk. Overwrite? (y = yes, n = no)"), "sn");

        if (c != 's') {
            editor_set_msg(e, MSG_TTL_MS, tr("Save cancelled"));
            return -1;
        }
    }
    if (d->hex)
        return editor_hex_save(e, d, target);
    if (d->img) {
        editor_set_err(e, MSG_TTL_MS, "%s", tr("An image is not saved by xted"));
        return -1;
    }
    if (d->trim_space)
        edit_trim_trailing(e, d);
    if (d->final_nl)
        d->buf.final_newline = 1;
    /* the formatter of the language, with the name the file keeps (a new name: after saving) */
    if (!target && !e->skip_format)
        fr = format_doc(e, d, d->buf.path, fname, sizeof fname, fmsg, sizeof fmsg);
    was_new = d->buf.is_new;
    if (enc_ready(e, d) < 0)
        return -1;
    n = doc_save(d, target, err, sizeof err);
    if (n < 0) {
        editor_set_err(e, MSG_TTL_MS, tr("Save error: %s"), err);
        return -1;
    }
    if (target || was_new) {
        size_t pos[2];

        doc_cursor(e, d, pos);
        recent_doc(e, d, pos);              /* a file with a name it did not have */
    }
    apply_cfg(e, d);
    if (target && !e->skip_format) {
        fr = format_doc(e, d, d->buf.path, fname, sizeof fname, fmsg, sizeof fmsg);
        if (fr == 1 && (enc_ready(e, d) < 0 || (n = doc_save(d, NULL, err, sizeof err)) < 0)) {
            editor_set_err(e, MSG_TTL_MS, tr("Save error: %s"), err);
            return -1;
        }
    }
    git_refresh_doc(e, d);
    diff_after_save(e, d);
    rec_sync(e, d, 0);                      /* its copy goes (or follows the new name) */
    if (target && e->sidebar_on)
        tree_refresh(&e->tree, NULL);       /* a file under a new name: in the browser too */
    if (fr == 1)
        editor_set_msg(e, MSG_TTL_MS, tr("%zu lines, %ld bytes written, formatted with %s"),
                       d->buf.nlines, n, fname);
    else if (fr == -2)
        editor_set_err(e, MSG_TTL_MS, tr("%zu lines, %ld bytes written without formatting: %s"),
                       d->buf.nlines, n, fmsg);
    else
        editor_set_msg(e, MSG_TTL_MS, tr("%zu lines, %ld bytes written"), d->buf.nlines, n);
    if (is_json(d)) {
        /* saved anyway, but an invalid JSON is said at once */
        size_t tn;
        char *t = doc_text(d, &tn), msg[200];
        JsonErr je;

        if (json_check(t, tn, json_lenient(d), &je) < 0) {
            json_error(e, &je, 0, msg, sizeof msg);
            editor_set_err(e, MSG_TTL_MS, "%s", msg);
        }
        free(t);
    }
    editor_snip_saved(e, d);
    return 0;
}

static int cmd_save(Editor *e)
{
    buf_undo_close(e->buf);
    return save_doc_as(e, e->doc, 0);
}

static void cmd_save_as(Editor *e)
{
    buf_undo_close(e->buf);
    save_doc_as(e, e->doc, 1);
}

static void cmd_save_all(Editor *e)
{
    size_t i, saved = 0;
    Doc *keep = e->doc;

    buf_undo_close(e->buf);
    for (i = 0; i < e->ndocs; i++) {
        Doc *d = e->docs[i];

        if (!d->buf.modified)
            continue;
        if (d->buf.path) {
            char err[256];
            size_t y, x;

            /* a character its encoding cannot write: asked like a single save */
            if (!buf_enc_check(&d->buf, &y, &x)) {
                show_doc(e, d);
                if (save_doc_as(e, d, 0) < 0)
                    return;
                saved++;
                continue;
            }
            if (doc_save(d, NULL, err, sizeof err) < 0) {
                editor_set_err(e, MSG_TTL_MS, tr("Error on «%s»: %s"), doc_base_name(d), err);
                return;
            }
            diff_after_save(e, d);
            saved++;
        } else {
            show_doc(e, d);
            if (save_doc_as(e, d, 0) < 0)
                return;
            saved++;
        }
    }
    if (e->doc != keep)
        show_doc(e, keep);
    editor_set_msg(e, MSG_TTL_MS, tr("%zu files saved"), saved);
}

/* Ctrl+N: a new empty buffer, with no name: Ctrl+S asks for one (in the file browser Ctrl+N
 * makes a file in the selected folder instead: browser_make). */
static void cmd_new_file(Editor *e)
{
    buf_undo_close(e->buf);
    install_doc(e, doc_new());
    editor_set_msg(e, MSG_TTL_MS, tr("New buffer: Ctrl+S saves it with a name"));
}

static void cmd_open(Editor *e)
{
    char path[sizeof e->prompt_text], err[256];

    if (prompt(e, tr("Open file: "), NULL, path, sizeof path) == 0)
        return;
    buf_undo_close(e->buf);
    if (!editor_open_doc(e, path, err, sizeof err))
        editor_set_err(e, MSG_TTL_MS, "%s: %s", path, err);
}

static void switch_doc(Editor *e, Doc *d)
{
    if (d == e->doc)
        return;
    buf_undo_close(e->buf);
    show_doc(e, d);
    on_disk_change(e, d);
}

static void cycle_doc(Editor *e, int delta)
{
    size_t i = doc_index(e, e->doc);

    if (e->ndocs < 2)
        return;
    switch_doc(e, e->docs[(i + e->ndocs + (size_t)(delta < 0 ? e->ndocs - 1 : 1)) % e->ndocs]);
}

/* Drops d from the list; panes that showed it show a neighbour instead. */
static void remove_doc(Editor *e, Doc *d)
{
    size_t i, n, k, pos[2];
    Win *w[64];

    doc_cursor(e, d, pos);
    recent_doc(e, d, pos);                  /* where it was left, for the next time */
    jump_forget(e, d);
    editor_hex_forget(e, d);

    /* its Markdown preview goes with it, and the panes that show it */
    for (i = 0; i < e->ndocs; i++) {
        Doc *p = e->docs[i];

        if (p != d && p->md && p->md->src == d) {
            n = layout_wins(&e->layout, w, 64);
            for (k = 0; k < n && k < 64; k++)
                if (w[k]->doc == p && layout_count(&e->layout) > 1)
                    layout_close(&e->layout, w[k]);
            p->md->src = NULL;
            remove_doc(e, p);
            i = (size_t)-1;             /* the list changed: from the start */
        } else if (p != d && p->diff_src == d) {
            n = layout_wins(&e->layout, w, 64);
            for (k = 0; k < n && k < 64; k++)
                if (w[k]->doc == p && layout_count(&e->layout) > 1)
                    layout_close(&e->layout, w[k]);
            p->diff_src = NULL;
            remove_doc(e, p);
            i = (size_t)-1;
        }
    }
    i = doc_index(e, d);
    memmove(&e->docs[i], &e->docs[i + 1], (e->ndocs - i - 1) * sizeof *e->docs);
    e->ndocs--;
    /* each pane that showed a buffer gets an empty one of its own, in the place of its tab; one
     * of xted's pages (help, output) gives way to the document beside it */
    n = layout_wins(&e->layout, w, 64);
    for (k = 0; k < n && k < 64; k++)
        if (w[k]->doc == d) {
            Doc *repl = d->scratch && e->ndocs > 0 ? e->docs[i > 0 ? i - 1 : 0] : blank_doc(e, i);

            w[k]->doc = repl;
            w[k]->view = repl->last;
        }
    run_doc_removed(e, d);
    ai_doc_removed(e, d);
    rec_detach(d, 1);                       /* saved, or its changes discarded */
    doc_free(d);
    load_win(e, e->layout.active);
}

void editor_swap_doc(Editor *e, Doc *old, Doc *nd, const View *v)
{
    size_t i, n, k;
    Win *w[64];
    int ask = old->rec_state == REC_ASK;    /* an orphan copy still to offer */

    editor_store_view(e);
    buf_undo_close(e->buf);
    add_doc(e, nd);
    i = doc_index(e, old);
    memmove(&e->docs[i + 2], &e->docs[i + 1], (e->ndocs - i - 2) * sizeof *e->docs);
    e->docs[i + 1] = nd;
    nd->last = *v;
    n = layout_wins(&e->layout, w, 64);
    for (k = 0; k < n && k < 64; k++)
        if (w[k]->doc == old) {
            w[k]->doc = nd;
            w[k]->view = *v;
        }
    remove_doc(e, old);
    rec_attach(e, nd, ask);                 /* after old let its lock go */
}

void editor_doc_ready(Editor *e, Doc *d)
{
    if (!d->scratch && !d->hex && !d->img && d->buf.nlines > 1)
        detect_indent(d);
    apply_cfg(e, d);
    git_refresh_doc(e, d);
}

void editor_close_doc(Editor *e, Doc *d)
{
    remove_doc(e, d);
}

/* Offers to save d. Returns 0 if the user cancelled. */
static int confirm_discard(Editor *e, Doc *d, int *all)
{
    char q[300];
    int c;

    if (!d->buf.modified || d->scratch)    /* a pane of xted's own, never a file */
        return 1;
    if (e->doc != d)
        show_doc(e, d);
    if (*all)
        c = 's';
    else {
        snprintf(q, sizeof q, tr("«%s» has unsaved changes. Save? (y = yes, n = no%s, Esc = cancel)"),
                 doc_base_name(d), e->ndocs > 1 ? tr(", a = save all") : "");
        c = ask(e, q, e->ndocs > 1 ? "snt" : "sn");
    }
    if (c == 0)
        return 0;
    if (c == 't') {
        *all = 1;
        c = 's';
    }
    if (c == 's' && save_doc_as(e, d, 0) < 0)
        return 0;
    return 1;
}

static void cmd_close_buffer(Editor *e)
{
    int all = 0;

    buf_undo_close(e->buf);
    if (!confirm_discard(e, e->doc, &all))
        return;
    remove_doc(e, e->doc);
}

static void cmd_quit(Editor *e)
{
    size_t i;
    int all = 0;

    buf_undo_close(e->buf);
    for (i = 0; i < e->ndocs; i++) {
        /* a buffer with no file is kept as it is, for the next time: no question */
        if (e->unsaved_owner && !e->docs[i]->buf.path && !e->docs[i]->scratch)
            continue;
        if (!confirm_discard(e, e->docs[i], &all))
            return;
    }
    /* every change saved or discarded: no copy is left for a recovery */
    e->rec_done = 1;
    for (i = 0; i < e->ndocs; i++)
        rec_detach(e->docs[i], 1);
    e->quit = 1;
}

int editor_split_at(Editor *e, int vertical, int pct)
{
    relayout(e);
    editor_store_view(e);
    return layout_split_at(&e->layout, vertical, pct) ? 0 : -1;
}

int editor_split(Editor *e, int vertical)
{
    return editor_split_at(e, vertical, 50);
}

void editor_focus(Editor *e, Win *w)
{
    editor_store_view(e);
    buf_undo_close(e->buf);
    load_win(e, w);
}

void editor_reload_view(Editor *e)
{
    load_win(e, e->layout.active);
}

int editor_ask(Editor *e, const char *question, const char *keys)
{
    return ask(e, question, keys);
}

/* The new pane has an empty buffer of its own. */
static void cmd_split(Editor *e, int vertical)
{
    Win *w;

    buf_undo_close(e->buf);
    if (editor_split(e, vertical) < 0) {
        editor_set_msg(e, MSG_TTL_MS, tr("Not enough room to split"));
        return;
    }
    w = e->layout.active;
    w->doc = blank_doc(e, doc_index(e, e->doc) + 1);
    w->view = w->doc->last;
    load_win(e, w);
}

/* An empty buffer goes with its pane, unless another pane shows it. */
static void cmd_close_win(Editor *e)
{
    Doc *d = e->doc;
    int drop;

    if (layout_count(&e->layout) < 2) {
        editor_set_msg(e, MSG_TTL_MS, tr("This is the only pane"));
        return;
    }
    editor_store_view(e);
    buf_undo_close(e->buf);
    drop = is_blank_doc(d) && doc_panes(e, d) == 1;
    layout_close(&e->layout, e->layout.active);
    load_win(e, e->layout.active);
    if (drop)
        remove_doc(e, d);
    relayout(e);
}

static void cmd_cycle_win(Editor *e, int delta)
{
    Win *old = e->layout.active;

    editor_store_view(e);
    buf_undo_close(e->buf);
    layout_cycle(&e->layout, delta);
    if (e->layout.active != old)
        load_win(e, e->layout.active);
}

static int is_printable(uint32_t code);

/* ---- picker, browser, session ----------------------------------------- */

static void add_file_item(const char *rel, void *ctx)
{
    picker_add(ctx, rel);
}

static char *under_root(const Editor *e, const char *rel)
{
    SBuf b = SBUF_INIT;

    if (e->root) {
        sbuf_adds(&b, e->root);
        sbuf_adds(&b, "/");
    }
    sbuf_adds(&b, rel);
    sbuf_add(&b, "", 1);
    return sbuf_steal(&b);
}

static void cmd_buffers(Editor *e)
{
    size_t i;

    picker_open(&e->picker, tr("Buffer"));
    e->picker_kind = PK_BUFFERS;
    e->pal_w1 = 0;
    for (i = 0; i < e->ndocs; i++) {
        const Doc *d = e->docs[i];
        SBuf b = SBUF_INIT;
        size_t n;
        int w;

        /* name, then the path after a unit separator: the renderer puts them in columns */
        sbuf_adds(&b, doc_base_name(d));
        if (d->buf.modified)
            sbuf_adds(&b, " *");
        n = b.len;
        w = (int)utf8_cols(b.p, n, n, 0);
        e->pal_w1 = w > e->pal_w1 ? w : e->pal_w1;
        sbuf_adds(&b, "\x1f");
        if (d->buf.path)
            sbuf_adds(&b, d->buf.path);
        sbuf_add(&b, "", 1);
        picker_add(&e->picker, b.p);
        sbuf_free(&b);
    }
    picker_filter(&e->picker);
    picker_select_item(&e->picker, doc_index(e, e->doc));
}

typedef struct {
    Editor *e;
    size_t cap;
} OutCtx;

static void outline_cb(void *ctx, int kind, const char *name, const char *sig, size_t y, size_t x)
{
    OutCtx *o = ctx;
    Editor *e = o->e;
    SBuf b = SBUF_INIT;
    static const char tag[] = { 'c', 'f', 'm', 'p', 'k' };

    /* RULE_CLASS, RULE_FUNC, RULE_METHOD, RULE_PROP, RULE_CONST in this order. The item is kind,
     * name, parameters and line, cut at the unit separator by the renderer into columns. */
    sbuf_addf(&b, "%c%s\x1f", kind >= RULE_CLASS && kind <= RULE_CONST ? tag[kind - RULE_CLASS] : '?',
              name);
    if ((kind == RULE_FUNC || kind == RULE_METHOD) && strlen(sig) < 48)
        sbuf_addf(&b, "(%s)", sig);
    else if (kind == RULE_FUNC || kind == RULE_METHOD)
        sbuf_adds(&b, "(...)");
    sbuf_addf(&b, "\x1f%zu", y + 1);
    sbuf_add(&b, "", 1);
    picker_add(&e->picker, b.p);
    sbuf_free(&b);
    if (e->noutline == o->cap) {
        o->cap = o->cap ? o->cap * 2 : 64;
        e->outline = xrealloc(e->outline, o->cap * 2 * sizeof *e->outline);
    }
    e->outline[2 * e->noutline] = y;
    e->outline[2 * e->noutline + 1] = x;
    e->noutline++;
}

static void cmd_symbols(Editor *e)
{
    OutCtx o;

    o.e = e;
    o.cap = e->noutline = 0;
    free(e->outline);
    e->outline = NULL;
    picker_open(&e->picker, tr("Symbols"));
    e->picker_kind = PK_SYMBOLS;
    if (!e->comp.sc)
        e->comp.sc = sym_cache_new();
    sym_budget(e->comp.sc, 0);
    sym_outline(e->comp.sc, e->doc, outline_cb, &o);
    if (e->picker.nitems == 0) {
        picker_close(&e->picker);
        editor_set_msg(e, MSG_TTL_MS, tr("No symbols in this file"));
        return;
    }
    /* column widths: name, parameters, line number */
    e->pal_w1 = e->pal_w2 = e->pal_w3 = 0;
    {
        size_t k;

        for (k = 0; k < e->picker.nitems; k++) {
            const char *n = e->picker.items[k] + 1, *a = strchr(n, '\x1f'), *l = a ? strchr(a + 1, '\x1f') : NULL;
            int w;

            if (!l)
                continue;
            w = (int)utf8_cols(n, (size_t)(a - n), (size_t)(a - n), 0);
            e->pal_w1 = w > e->pal_w1 ? w : e->pal_w1;
            w = (int)utf8_cols(a + 1, (size_t)(l - a - 1), (size_t)(l - a - 1), 0);
            e->pal_w2 = w > e->pal_w2 ? w : e->pal_w2;
            w = (int)strlen(l + 1);
            e->pal_w3 = w > e->pal_w3 ? w : e->pal_w3;
        }
    }
    picker_filter(&e->picker);
    /* start on the last definition at or above the cursor */
    {
        size_t k, best = 0;

        for (k = 0; k < e->noutline; k++)
            if (e->outline[2 * k] <= e->cy)
                best = k;
        picker_select_item(&e->picker, best);
    }
}

#define FILES_STEP_US 15000     /* time one step of the project walk may take */

static void files_scan_stop(Editor *e)
{
    files_scan_free(e->fscan);
    e->fscan = NULL;
    e->picker.loading = 0;
}

/* One step of the walk that fills the file list: the list is refiltered and, at the end,
 * the indicator goes away. */
static void files_scan_pump(Editor *e)
{
    int done = files_scan_step(e->fscan, add_file_item, &e->picker, FILES_STEP_US);

    e->picker.spin++;
    picker_refilter(&e->picker);
    if (done) {
        files_scan_stop(e);
        if (e->picker.nitems == 0)
            editor_set_msg(e, MSG_TTL_MS, tr("No files found"));
    }
}

static void cmd_quick_open(Editor *e)
{
    files_scan_stop(e);
    picker_open(&e->picker, "File");
    e->picker_kind = PK_FILES;
    e->fscan = files_scan_begin(e->root ? e->root : ".", NULL);
    e->picker.loading = 1;
    /* a small project is complete before the first frame; a big one goes on in the loop */
    files_scan_pump(e);
}

static void save_settings_to(Editor *e, size_t idx);
static void recent_open(Editor *e, size_t idx);
static void rec_open(Editor *e, size_t idx);
static void rec_discard(Editor *e);

static void palette_open(Editor *e, const char *query);
static void theme_choose(Editor *e, long idx);
static void show_theme(Editor *e, size_t idx);

/* The list of the clipboard history: an item per entry of the kill ring (same index), a preview
 * and, after a unit separator, its size. */
static void clips_fill(Editor *e, const char *query, size_t sel)
{
    size_t i, k;

    picker_open(&e->picker, tr("Clipboard history"));
    e->picker_kind = PK_CLIPS;
    for (i = 0; i < e->clip.count; i++) {
        const ClipEntry *c = clip_get(&e->clip, i);
        SBuf b = SBUF_INIT;
        size_t lines = 0, chars = 0, start = 0, sp = 0;
        char info[96];

        while (start < c->n && (c->text[start] == '\n' || c->text[start] == ' ' ||
                                c->text[start] == '\t' || c->text[start] == '\r'))
            start++;                    /* the preview starts at the first text */
        for (k = 0; k < c->n; k++) {
            lines += c->text[k] == '\n';
            chars += ((unsigned char)c->text[k] & 0xC0) != 0x80;     /* not a continuation */
        }
        if (c->n > 0 && c->text[c->n - 1] != '\n')
            lines++;
        for (k = start; k < c->n && b.len < 400; k++) {
            unsigned char ch = (unsigned char)c->text[k];

            if (ch == '\n') {
                if (k + 1 < c->n)
                    sbuf_adds(&b, e->glyphs == GLYPHS_ASCII ? " | " : " \xe2\x8f\x8e ");
                sp = 1;
            } else if (ch == ' ' || ch == '\t' || ch == '\r') {
                if (!sp)
                    sbuf_adds(&b, " ");
                sp = 1;
            } else if (ch < 0x20 || ch == 0x7f || ch == 0x1f) {
                sbuf_adds(&b, "?");
                sp = 0;
            } else {
                sbuf_add(&b, (const char *)&c->text[k], 1);
                sp = 0;
            }
        }
        if (lines == 1)
            snprintf(info, sizeof info, tr("%zu chars"), chars);
        else
            snprintf(info, sizeof info, tr("%zu lines, %zu chars"), lines, chars);
        sbuf_adds(&b, "\x1f");
        sbuf_adds(&b, info);
        if (c->whole_line)
            sbuf_addf(&b, ", %s", tr("whole line"));
        sbuf_add(&b, "", 1);
        picker_add(&e->picker, b.p);
        sbuf_free(&b);
    }
    if (query) {
        snprintf(e->picker.query, sizeof e->picker.query, "%s", query);
        e->picker.qlen = strlen(e->picker.query);
    }
    picker_filter(&e->picker);
    if (sel < e->picker.nshown)
        e->picker.sel = sel;
}

void editor_cmd_clip_history(Editor *e)
{
    edit_clip_sync(e);
    if (e->clip.count == 0) {
        editor_set_msg(e, MSG_TTL_MS, "%s", tr("The clipboard history is empty"));
        return;
    }
    clips_fill(e, NULL, 0);
}

static void enc_list(Editor *e, int save)
{
    int i;

    picker_open(&e->picker, save ? tr("Save with encoding") : tr("Reopen with encoding"));
    e->picker_kind = PK_ENCODINGS;
    e->enc_save = save;
    for (i = 0; i < ENC_COUNT; i++)
        picker_add(&e->picker, buf_enc_name(i));
    picker_filter(&e->picker);
    if ((size_t)e->buf->enc < e->picker.nshown)
        e->picker.sel = (size_t)e->buf->enc;
}

void editor_cmd_reopen_encoding(Editor *e)
{
    if (e->doc->scratch || !e->buf->path || e->buf->is_new) {
        editor_set_msg(e, MSG_TTL_MS, "%s", tr("There is no file on disk to read again"));
        return;
    }
    enc_list(e, 0);
}

void editor_cmd_save_encoding(Editor *e)
{
    if (e->doc->scratch) {
        editor_set_msg(e, MSG_TTL_MS, "%s", tr("This buffer is not saved"));
        return;
    }
    enc_list(e, 1);
}

/* The encoding chosen in the list: the file read again in it, or saved in it. */
static void enc_choose(Editor *e, int enc)
{
    Doc *d = e->doc;
    char err[256];
    size_t y, x;

    if (!e->enc_save) {
        int old = d->enc_force;

        if (d->buf.modified &&
            ask(e, tr("The changes not saved will be lost. Read the file again? (y = yes, n = no)"),
                "sn") != 's')
            return;
        buf_undo_close(e->buf);
        d->enc_force = enc;
        if (doc_reload(d, err, sizeof err) < 0) {
            d->enc_force = old;
            editor_set_err(e, MSG_TTL_MS, tr("Reload failed: %s"), err);
            return;
        }
        view_clamp(&d->buf, &e->layout.active->view);
        load_win(e, e->layout.active);
        git_refresh_doc(e, d);
        editor_set_msg(e, MSG_TTL_MS, tr("Read again as %s"), buf_enc_name(d->buf.enc));
        return;
    }
    {
        int old = d->buf.enc, old_force = d->enc_force;

        d->buf.enc = enc;
        if (!buf_enc_check(&d->buf, &y, &x)) {
            d->buf.enc = old;
            editor_set_err(e, MSG_TTL_MS, tr("%s cannot write a character of line %zu, column %zu"),
                           buf_enc_name(enc), y + 1,
                           utf8_cols(d->buf.lines[y].s, d->buf.lines[y].len, x, d->tabw) + 1);
            return;
        }
        d->enc_force = enc;
        buf_undo_close(e->buf);
        if (save_doc_as(e, d, 0) < 0) {
            d->buf.enc = old;
            d->enc_force = old_force;
        }
    }
}

void editor_cmd_clip_clear(Editor *e)
{
    clip_free(&e->clip);
    e->paste_valid = 0;
    editor_set_msg(e, MSG_TTL_MS, "%s", tr("Clipboard history cleared"));
}

/* Del in the clipboard history: the entry chosen goes, the list stays with the same query. */
static void clips_remove(Editor *e)
{
    long idx = picker_chosen(&e->picker);
    char query[PICKER_QMAX];
    size_t sel = e->picker.sel;

    if (idx < 0)
        return;
    snprintf(query, sizeof query, "%s", e->picker.query);
    clip_remove(&e->clip, (size_t)idx);
    e->paste_valid = 0;                 /* Alt+V would count from a moved entry */
    if (e->clip.count == 0) {
        picker_close(&e->picker);
        editor_set_msg(e, MSG_TTL_MS, "%s", tr("The clipboard history is empty"));
        return;
    }
    clips_fill(e, query, sel > 0 && sel >= e->picker.nshown - 1 ? sel - 1 : sel);
    if (e->picker.nshown > 0 && e->picker.sel >= e->picker.nshown)
        e->picker.sel = e->picker.nshown - 1;
}

static void picker_accept(Editor *e)
{
    long idx = picker_chosen(&e->picker);
    int kind = e->picker_kind;

    if (kind == PK_MACROS) {
        if (idx >= 0)
            editor_macro_pick(e, (size_t)idx);
        return;
    }
    if (kind == PK_COMMANDS && idx >= 0) {
        int c = (int)e->pal[idx];

        e->pal_last = (size_t)c;
        /* the theme has a list of its own, which takes the place of the palette */
        if (commands[c].state != ST_NONE && commands[c].state != ST_THEME) {
            /* a setting: it changes, the palette stays open and shows the new value */
            char query[PICKER_QMAX];
            size_t top = e->picker.top, sel = e->picker.sel;

            snprintf(query, sizeof query, "%s", e->picker.query);
            command_run(e, c);
            palette_open(e, query);
            /* same items in the same order: the list looks as it did, only the values change */
            if (sel < e->picker.nshown) {
                e->picker.sel = sel;
                e->picker.top = top;
            }
            return;
        }
    }
    picker_close(&e->picker);
    if (kind == PK_THEMES) {
        theme_choose(e, idx);
        return;
    }
    if (idx < 0)
        return;
    if (kind == PK_RECENT) {
        recent_open(e, (size_t)idx);
        return;
    }
    if (kind == PK_CLIPS) {
        edit_paste_entry(e, (size_t)idx);
        return;
    }
    if (kind == PK_ENCODINGS) {
        enc_choose(e, (int)idx);
        return;
    }
    if (kind == PK_RECOVER) {
        rec_open(e, (size_t)idx);
        return;
    }
    if (kind == PK_SNIPPETS || kind == PK_SNIPLANGS || kind == PK_SNIPDEST || kind == PK_SNIPCOPY) {
        editor_snip_pick(e, kind, (size_t)idx);
        return;
    }
    if (kind == PK_BUFFERS) {
        if ((size_t)idx < e->ndocs)
            switch_doc(e, e->docs[idx]);
    } else if (kind == PK_RESULTS) {
        find_open_result(e, (size_t)idx);
    } else if (kind == PK_SAVECFG) {
        save_settings_to(e, (size_t)idx);
    } else if (kind == PK_SYMBOLS) {
        if ((size_t)idx < e->noutline && e->outline[2 * idx] < e->buf->nlines) {
            editor_jump_mark(e);
            buf_undo_close(e->buf);
            e->cy = e->outline[2 * idx];
            e->cx = e->outline[2 * idx + 1];
            if (e->cx > e->buf->lines[e->cy].len)
                e->cx = e->buf->lines[e->cy].len;
            e->want_col = editor_cursor_col(e);
            e->sel_on = 0;
        }
    } else if (kind == PK_TAGS) {
        find_open_tag(e, (size_t)idx);
    } else if (kind == PK_COMMANDS) {
        command_run(e, (int)e->pal[idx]);
    } else if (kind == PK_FILES) {
        char err[256], *path = under_root(e, e->picker.items[idx]);

        buf_undo_close(e->buf);
        if (!editor_open_doc(e, path, err, sizeof err))
            editor_set_err(e, MSG_TTL_MS, "%s: %s", path, err);
        free(path);
    }
}

static void handle_picker(Editor *e, Key k)
{
    Picker *p = &e->picker;

    if ((e->picker_kind == PK_KEYS || e->picker_kind == PK_KEYDEL) && editor_keys_list_key(e, k))
        return;
    if (editor_macro_list_key(e, k) || editor_ai_models_key(e, k) || editor_cmdlist_key(e, k) ||
        editor_savedir_key(e, k))
        return;
    if (k.code == KEY_ESC || k.code == CTRL('p') || k.code == CTRL('e') ||
        k.code == CTRL('q')) {
        if (e->picker_kind == PK_COMMANDS && picker_chosen(p) >= 0)
            e->pal_last = e->pal[picker_chosen(p)];     /* the next palette opens here */
        picker_close(p);
        if (e->picker_kind == PK_THEMES)
            show_theme(e, e->theme_idx);
    } else if (k.code == KEY_ENTER) {
        picker_accept(e);
    } else if (k.code == KEY_DEL && e->picker_kind == PK_CLIPS) {
        clips_remove(e);
    } else if (k.code == KEY_DEL && e->picker_kind == PK_RECOVER) {
        rec_discard(e);
    } else if (k.code == KEY_UP) {
        picker_move(p, -1);
    } else if (k.code == KEY_DOWN) {
        picker_move(p, 1);
    } else if (k.code == KEY_PGUP) {
        picker_move(p, -PICKER_ROWS);
    } else if (k.code == KEY_PGDN) {
        picker_move(p, PICKER_ROWS);
    } else if (editor_field_key(e, p->query, sizeof p->query, &p->qlen, &p->qback, k)
               == LE_CHANGED) {
        picker_filter(p);
        editor_keys_typed(e);
    }
    theme_preview(e);
}

void editor_show_tree(Editor *e, const char *dir)
{
    free(e->root);
    e->root = xstrdup(dir);
    if (e->tree_ready)
        tree_free(&e->tree);
    tree_init(&e->tree, dir);
    e->tree_ready = 1;
    e->sidebar_on = 1;
    e->sidebar_focus = 1;
}

static void cmd_toggle_tree(Editor *e)
{
    if (!e->sidebar_on) {
        if (!e->tree_ready) {
            tree_init(&e->tree, e->root ? e->root : ".");
            e->tree_ready = 1;
        } else {
            tree_refresh(&e->tree, NULL);   /* what others made or removed meanwhile */
        }
        e->sidebar_on = 1;
        e->sidebar_focus = 1;
    } else if (e->sidebar_focus) {
        e->sidebar_on = 0;
        e->sidebar_focus = 0;
    } else {
        e->sidebar_focus = 1;
    }
    relayout(e);
    render_invalidate(e->render);
}

/* ---- making, renaming, removing in the file browser ---------------------------- */

/* The folder of the selected row, as the start of a name: "src/" ("" for the root). */
static void tree_sel_dir(Editor *e, char *out, size_t n)
{
    const TreeEntry *en = e->tree.sel < e->tree.n ? &e->tree.e[e->tree.sel] : NULL;
    const char *p = en ? en->path : ".", *slash;
    size_t len;

    if (en && !en->is_dir) {
        slash = strrchr(p, '/');
        len = slash ? (size_t)(slash - p) : 0;
    } else {
        len = strcmp(p, ".") == 0 ? 0 : strlen(p);
    }
    if (len + 2 > n)
        len = 0;
    memcpy(out, p, len);
    if (len && out[len - 1] != '/')
        out[len++] = '/';
    out[len] = '\0';
}

/* Asks the name of a new file (folder: of a folder) in the selected folder and makes it: the
 * file empty, opened; the folder shown, selected. A folder in the way must be there already. */
static void browser_make(Editor *e, int folder)
{
    char init[sizeof e->prompt_text], path[sizeof e->prompt_text], err[256], *dir, *ds;
    struct stat st;
    int fd;

    tree_sel_dir(e, init, sizeof init);
    if (prompt(e, folder ? tr("New folder: ") : tr("New file: "), init, path, sizeof path) == 0)
        return;
    sys_path_fix(path);
    if (path[strlen(path) - 1] == '/')
        path[strlen(path) - 1] = '\0';
    if (!path[0] || strcmp(path, init) == 0) {
        editor_set_msg(e, MSG_TTL_MS, tr("Write the name after the folder"));
        return;
    }
    if (stat(path, &st) == 0) {
        editor_set_err(e, MSG_TTL_MS, tr("«%s» exists already"), path);
        tree_refresh(&e->tree, path);
        return;
    }
    dir = xstrdup(path);
    ds = strrchr(dir, '/');
    if (ds && ds != dir) {
        *ds = '\0';
        if (stat(dir, &st) != 0 || !S_ISDIR(st.st_mode)) {
            editor_set_err(e, MSG_TTL_MS, tr("The folder «%s» does not exist"), dir);
            free(dir);
            return;
        }
    }
    free(dir);
    if (folder) {
        if (sys_mkdir(path, 0777) < 0) {
            editor_set_err(e, MSG_TTL_MS, tr("Cannot create «%s»: %s"), path, strerror(errno));
            return;
        }
        tree_refresh(&e->tree, path);
        editor_set_msg(e, MSG_TTL_MS, tr("New folder «%s» created"), path);
        return;
    }
    fd = open(path, O_WRONLY | O_CREAT | O_EXCL, 0666);
    if (fd < 0 || close(fd) < 0) {
        editor_set_err(e, MSG_TTL_MS, tr("Cannot create «%s»: %s"), path, strerror(errno));
        return;
    }
    tree_refresh(&e->tree, path);
    buf_undo_close(e->buf);
    if (!editor_open_doc(e, path, err, sizeof err)) {
        editor_set_err(e, MSG_TTL_MS, "%s: %s", path, err);
        return;
    }
    e->sidebar_focus = 0;                   /* to write in it */
    editor_set_msg(e, MSG_TTL_MS, tr("New file «%s» created"), path);
}

/* The buffers of files under old (a file, or a folder) take the paths under new. */
static void docs_moved(Editor *e, const char *old_real, const char *new_real)
{
    size_t i, ol = strlen(old_real);
    char real[PATH_MAX];

    for (i = 0; i < e->ndocs; i++) {
        Doc *d = e->docs[i];
        SBuf b = SBUF_INIT;

        if (!d->buf.path || !sys_realpath(d->buf.path, real) || strncmp(real, old_real, ol) != 0 ||
            (real[ol] != '\0' && real[ol] != '/'))
            continue;
        sbuf_adds(&b, new_real);
        sbuf_adds(&b, real + ol);
        sbuf_add(&b, "", 1);
        free(d->buf.path);
        d->buf.path = sbuf_steal(&b);
    }
}

static void browser_rename(Editor *e)
{
    const TreeEntry *en = e->tree.sel < e->tree.n ? &e->tree.e[e->tree.sel] : NULL;
    char to[sizeof e->prompt_text], old_real[PATH_MAX], new_real[PATH_MAX], *from;
    struct stat st;

    if (!en || e->tree.sel == 0)
        return;                             /* not the root */
    from = xstrdup(en->path);
    if (prompt(e, tr("Rename to: "), from, to, sizeof to) == 0 || strcmp(to, from) == 0) {
        free(from);
        return;
    }
    sys_path_fix(to);
    if (stat(to, &st) == 0) {
        editor_set_err(e, MSG_TTL_MS, tr("«%s» exists already"), to);
    } else if (!sys_realpath(from, old_real) || sys_rename(from, to) < 0) {
        editor_set_err(e, MSG_TTL_MS, tr("Cannot rename «%s»: %s"), from, strerror(errno));
    } else {
        if (sys_realpath(to, new_real))
            docs_moved(e, old_real, new_real);
        tree_refresh(&e->tree, to);
        editor_set_msg(e, MSG_TTL_MS, tr("«%s» renamed to «%s»"), from, to);
    }
    free(from);
}

/* A file, or an empty folder, after a question. A buffer of the file stays, as not saved. */
static void browser_delete(Editor *e)
{
    const TreeEntry *en = e->tree.sel < e->tree.n ? &e->tree.e[e->tree.sel] : NULL;
    char q[PATH_MAX + 80], real[PATH_MAX], other[PATH_MAX], *path;
    unsigned char *mine;
    int dir, r;
    size_t i;

    if (!en || e->tree.sel == 0)
        return;
    path = xstrdup(en->path);
    dir = en->is_dir;
    snprintf(q, sizeof q, dir ? tr("Delete the folder «%s»? (y = yes, n = no)")
                              : tr("Delete «%s»? (y = yes, n = no)"), path);
    if (ask(e, q, "sn") != 's') {
        e->msg[0] = '\0';
        free(path);
        return;
    }
    /* the buffers of the file, found while it is there */
    r = sys_realpath(path, real) != NULL;
    mine = xmalloc(e->ndocs + 1);
    for (i = 0; i < e->ndocs; i++)
        mine[i] = r && !dir && e->docs[i]->buf.path && sys_realpath(e->docs[i]->buf.path, other) &&
                  strcmp(other, real) == 0;
    if ((dir ? sys_rmdir(path) : unlink(path)) < 0) {
        editor_set_err(e, MSG_TTL_MS, dir && (errno == ENOTEMPTY || errno == EEXIST)
                                          ? tr("«%s» is not empty") : tr("Cannot delete «%s»: %s"),
                       path, strerror(errno));
        free(mine);
        free(path);
        return;
    }
    for (i = 0; i < e->ndocs; i++)
        if (mine[i])
            e->docs[i]->buf.modified = 1;   /* its text is only here now */
    free(mine);
    tree_refresh(&e->tree, NULL);
    editor_set_msg(e, MSG_TTL_MS, tr("«%s» deleted"), path);
    free(path);
}

/* Returns 0 for keys the browser leaves to the normal commands (Ctrl and Alt combinations). */
static int handle_tree(Editor *e, Key k)
{
    Tree *t = &e->tree;
    TreeEntry *en = t->sel < t->n ? &t->e[t->sel] : NULL;
    size_t page = e->rows > 4 ? (size_t)e->rows - 4 : 1;

    switch (k.code) {
    case KEY_ESC:
        e->sidebar_focus = 0;
        break;
    case CTRL('b'):
        cmd_toggle_tree(e);
        break;
    case KEY_UP:
        if (t->sel > 0)
            t->sel--;
        break;
    case KEY_DOWN:
        if (t->sel + 1 < t->n)
            t->sel++;
        break;
    case KEY_PGUP:
        t->sel = t->sel > page ? t->sel - page : 0;
        break;
    case KEY_PGDN:
        t->sel = t->sel + page < t->n ? t->sel + page : t->n - 1;
        break;
    case KEY_HOME:
        t->sel = 0;
        break;
    case KEY_END:
        t->sel = t->n - 1;
        break;
    case KEY_LEFT:
        tree_left(t);
        break;
    case KEY_F7:
        browser_make(e, 1);
        break;
    case KEY_F2:
        browser_rename(e);
        break;
    case KEY_DEL:
        browser_delete(e);
        break;
    case KEY_RIGHT:
    case KEY_ENTER:
        if (!en)
            break;
        if (en->is_dir) {
            if (k.code == KEY_ENTER || !en->open)
                tree_toggle(t, t->sel);
        } else {
            char err[256], *path = xstrdup(en->path);

            buf_undo_close(e->buf);
            if (editor_open_doc(e, path, err, sizeof err))
                e->sidebar_focus = 0;
            else
                editor_set_err(e, MSG_TTL_MS, "%s: %s", path, err);
            free(path);
        }
        break;
    default:
        /* the key of New file (Ctrl+N): a file in the selected folder */
        if (keymap_find(&e->km, k) == command_by_id("new_file")) {
            browser_make(e, 0);
            break;
        }
        if ((k.mods & (MOD_CTRL | MOD_ALT)) || (k.code >= KEY_F1 && k.code <= KEY_F12) ||
            (k.code < 0x20 && k.code != KEY_ENTER && k.code != KEY_TAB))
            return 0;                   /* the other function keys (F1, F10…) work here too */
        break;
    }
    return 1;
}

/* The panes as a prefix expression: "V50 <a> <b>" (side by side, a gets 50%),
 * "H30 <a> <b>" (stacked), or a leaf "W<doc>,<line>,<col>,<rowoff>,<coloff>" ("P" for the
 * Markdown preview of that document). */
static void ser_layout(SBuf *b, const Node *n, const int *docmap, const Editor *e)
{
    if (n->win) {
        const View *v = &n->win->view;
        const Doc *md_src = n->win->doc->md ? n->win->doc->md->src : NULL;
        int chat = n->win->doc == e->ai.chatdoc;
        int idx = chat ? 0 : docmap[doc_index(e, md_src ? md_src : n->win->doc)];

        /* a Markdown preview is written as the preview of its source: P<doc>; the AI chat as
         * A0, its text kept apart in the session */
        sbuf_addf(b, "%c%d,%zu,%zu,%zu,%zu ", chat ? 'A' : md_src ? 'P' : 'W', idx < 0 ? -1 : idx,
                  v->cy, v->cx, v->rowoff, v->coloff);
        return;
    }
    sbuf_addf(b, "%c%d ", n->vertical ? 'V' : 'H', (n->frac + 5) / 10);
    ser_layout(b, n->a, docmap, e);
    ser_layout(b, n->b, docmap, e);
}

typedef struct PNode {
    int vertical, pct, leaf, preview, chat;
    long doc;
    size_t y, x, ro, co;
    struct PNode *a, *b;
} PNode;

static void pnode_free(PNode *n)
{
    if (!n)
        return;
    pnode_free(n->a);
    pnode_free(n->b);
    free(n);
}

/* Parses what ser_layout wrote; NULL if the text is malformed. */
static PNode *parse_layout(const char **p, int depth, int *count)
{
    PNode *n;
    int used = 0;

    while (**p == ' ')
        (*p)++;
    if (depth > 8 || ++*count > 32 || !**p)
        return NULL;
    n = xmalloc(sizeof *n);
    memset(n, 0, sizeof *n);
    if (**p == 'W' || **p == 'P' || **p == 'A') {
        if (sscanf(*p + 1, "%ld,%zu,%zu,%zu,%zu%n", &n->doc, &n->y, &n->x, &n->ro, &n->co,
                   &used) < 5) {
            free(n);
            return NULL;
        }
        n->leaf = 1;
        n->preview = **p == 'P';
        n->chat = **p == 'A';
        *p += 1 + used;
        return n;
    }
    if ((**p != 'V' && **p != 'H') || sscanf(*p + 1, "%d%n", &n->pct, &used) < 1) {
        free(n);
        return NULL;
    }
    n->vertical = **p == 'V';
    *p += 1 + used;
    n->a = parse_layout(p, depth + 1, count);
    n->b = n->a ? parse_layout(p, depth + 1, count) : NULL;
    if (!n->b) {
        pnode_free(n);
        return NULL;
    }
    return n;
}

/* Rebuilds the panes below the active one. Returns -1 if they do not fit. */
static int build_layout(Editor *e, const PNode *n, Doc *const *opened, size_t nopened)
{
    if (n->leaf) {
        Win *w = e->layout.active;

        w->doc = n->doc >= 0 && (size_t)n->doc < nopened && opened[n->doc] ? opened[n->doc]
                 : n->doc == -1 && !n->chat ? blank_doc(e, e->ndocs) : e->doc;
        if (n->preview && w->doc->syn && strcmp(syn_name(w->doc->syn), "Markdown") == 0)
            w->doc = preview_doc(e, w->doc);
        if (n->chat && e->ai.chatdoc)
            w->doc = e->ai.chatdoc;
        memset(&w->view, 0, sizeof w->view);
        w->view.cy = n->y;
        w->view.cx = n->x;
        w->view.rowoff = n->ro;
        w->view.coloff = n->co;
        w->view.want_col = 0;
        return 0;
    }
    {
        Win *old = e->layout.active, *nw;

        relayout(e);
        nw = layout_split_at(&e->layout, n->vertical, n->pct);
        if (!nw)
            return -1;
        e->layout.active = old;
        if (build_layout(e, n->a, opened, nopened) < 0)
            return -1;
        e->layout.active = nw;
        return build_layout(e, n->b, opened, nopened);
    }
}

void editor_save_session(Editor *e)
{
    run_shutdown(e);
    ai_shutdown(e);
    Session s;
    char *file = session_file();
    size_t i;
    int *docmap;
    SBuf lay = SBUF_INIT;
    Win *w[64];
    size_t nw, k;

    editor_store_view(e);
    /* the files still open go to the recent ones with their cursor, the active one on top */
    for (i = 0; i <= e->ndocs; i++) {
        const Doc *d = i < e->ndocs ? e->docs[i] : e->doc;
        size_t pos[2];

        if (i < e->ndocs && d == e->doc)
            continue;
        doc_cursor(e, d, pos);
        recent_doc(e, d, pos);
    }
    if (!file)
        return;
    memset(&s, 0, sizeof s);
    docmap = xmalloc(e->ndocs * sizeof *docmap);
    for (i = 0; i < e->ndocs; i++) {
        const Doc *d = e->docs[i];
        char *abs;

        docmap[i] = -1;
        if (!d->buf.path || d->buf.is_new)
            continue;
        abs = sys_realpath(d->buf.path, NULL);
        if (!abs)
            continue;
        if (d == e->doc)
            s.active = s.n;
        docmap[i] = (int)s.n;
        session_add(&s, abs, d->last.cy, d->last.cx, d->last.rowoff);
        if (d->hex) {
            s.e[s.n - 1].hex = 1;
            s.e[s.n - 1].hoff = d->last.hoff;
            s.e[s.n - 1].htop = d->last.htop;
        }
        free(abs);
    }
    if (s.n > 0) {
        ser_layout(&lay, e->layout.root, docmap, e);
        sbuf_add(&lay, "", 1);
        s.layout = sbuf_steal(&lay);
        nw = layout_wins(&e->layout, w, 64);
        for (k = 0; k < nw && k < 64; k++)
            if (w[k] == e->layout.active)
                s.activewin = k;
        s.sidebar = e->sidebar_on;
        if (editor_ai_chat_shown(e)) {
            const Buffer *cb = &e->ai.chatdoc->buf;
            size_t tl;
            char *t = buf_get_range(cb, 0, 0, cb->nlines - 1, cb->lines[cb->nlines - 1].len, &tl);
            long ctx = -1;

            const char *dr = e->ai.draft ? e->ai.draft : "";   /* ai_shutdown left it there */

            for (i = 0; i < e->ndocs; i++)
                if (e->docs[i] == e->ai.ctx)
                    ctx = docmap[i];
            session_set_chat(&s, ctx, e->ai.conv.p ? e->ai.conv.p : "", e->ai.conv.len, t, tl,
                             dr, strlen(dr));
            free(t);
        }
    }
    session_save(file, &s);
    session_free(&s);
    free(docmap);
    free(file);
}

int editor_restore_session(Editor *e)
{
    Session s;
    char *file = session_file();
    size_t i, opened = 0;
    Doc *active = NULL, **docs_by_entry;
    char err[256];

    if (!file)
        return 0;
    if (session_load(file, &s) < 0) {
        free(file);
        return 0;
    }
    free(file);
    docs_by_entry = xmalloc((s.n ? s.n : 1) * sizeof *docs_by_entry);
    for (i = 0; i < s.n; i++) {
        Doc *d = editor_open_doc(e, s.e[i].path, err, sizeof err);

        docs_by_entry[i] = NULL;
        if (!d || d->buf.is_new) {
            if (d)
                remove_doc(e, d);
            continue;
        }
        docs_by_entry[i] = d;
        e->cy = s.e[i].y < e->buf->nlines ? s.e[i].y : e->buf->nlines - 1;
        e->cx = s.e[i].x < cur_line(e)->len ? s.e[i].x : cur_line(e)->len;
        e->rowoff = s.e[i].rowoff;
        e->rowsub = 0;
        e->want_col = editor_cursor_col(e);
        editor_store_view(e);
        if (s.e[i].hex) {
            Doc *hd;

            editor_activate(e, d);
            if ((hd = editor_hex_switch(e, d, 1))) {
                d = docs_by_entry[i] = hd;
                e->layout.active->view.hoff = s.e[i].hoff;
                e->layout.active->view.htop = s.e[i].htop;
                d->last = e->layout.active->view;
            }
        }
        opened++;
        if (i == s.active)
            active = d;
    }
    if (active)
        editor_activate(e, active);
    if (opened > 0 && s.chat)
        editor_ai_restore(e, s.chat_ctx >= 0 && (size_t)s.chat_ctx < s.n ? docs_by_entry[s.chat_ctx]
                                                                          : NULL,
                          s.conv, s.convlen, s.chat_text, s.chat_textlen, s.draft, s.draftlen);
    if (opened > 0 && s.layout) {
        const char *p = s.layout;
        int count = 0;
        PNode *tree = parse_layout(&p, 0, &count);

        if (tree && !tree->leaf) {
            Win *w[64];
            size_t nw;

            build_layout(e, tree, docs_by_entry, s.n);
            nw = layout_wins(&e->layout, w, 64);
            e->layout.active = w[s.activewin < nw && s.activewin < 64 ? s.activewin : 0];
            load_win(e, e->layout.active);
        }
        pnode_free(tree);
    }
    if (opened > 0 && s.sidebar) {
        if (!e->tree_ready) {
            tree_init(&e->tree, e->root ? e->root : ".");
            e->tree_ready = 1;
        }
        e->sidebar_on = 1;
    }
    free(docs_by_entry);
    session_free(&s);
    return (int)opened;
}

/* ---- dispatch ---------------------------------------------------------- */

static int is_printable(uint32_t code)
{
    return code >= 0x20 && code < KEY_SPECIAL && code != 0x7F && !(code >= 0x80 && code < 0xA0);
}

/* Typing, Backspace and Delete keep one undo group open, so a run of them
 * is undone in one step; every other key closes it. */
static int is_typing(Key k)
{
    if (k.mods & (MOD_ALT | MOD_CTRL))
        return 0;
    if (k.code == KEY_BACKSPACE || k.code == 8 || k.code == KEY_DEL)
        return 1;
    if (k.code == KEY_TAB)
        return !(k.mods & MOD_SHIFT);
    return is_printable(k.code);
}

static int handle_plain(Editor *e, Key k, int shift, int ctrl)
{
    switch (k.code) {
    case KEY_UP:
        sel_begin(e, shift);
        move_vertical(e, -1);
        return 1;
    case KEY_DOWN:
        sel_begin(e, shift);
        move_vertical(e, 1);
        return 1;
    case KEY_PGUP:
        sel_begin(e, shift);
        move_page(e, 0);
        return 1;
    case KEY_PGDN:
        sel_begin(e, shift);
        move_page(e, 1);
        return 1;
    case KEY_LEFT:
        if (!shift && edit_sel_active(e)) {
            edit_sel_collapse(e, 0);
            break;
        }
        sel_begin(e, shift);
        if (ctrl)
            move_word_left(e);
        else
            move_left(e);
        break;
    case KEY_RIGHT:
        if (!shift && edit_sel_active(e)) {
            edit_sel_collapse(e, 1);
            break;
        }
        sel_begin(e, shift);
        if (ctrl)
            move_word_right(e);
        else
            move_right(e);
        break;
    case KEY_HOME:
        sel_begin(e, shift);
        if (ctrl) {
            e->cy = 0;
            e->cx = 0;
        } else {
            move_home(e);
        }
        break;
    case KEY_END:
        sel_begin(e, shift);
        if (ctrl)
            e->cy = e->buf->nlines - 1;
        e->cx = cur_line(e)->len;
        break;
    case KEY_ENTER:
        edit_newline(e);
        break;
    case KEY_BACKSPACE:
    case 8:
        if (!edit_backspace_pair(e))
            edit_backspace(e);
        break;
    case KEY_DEL:
        edit_delete(e);
        break;
    case KEY_TAB:
        if (ctrl)
            break;
        if (shift)
            edit_dedent(e);
        else
            edit_tab(e);
        break;
    case KEY_ESC:
        e->sel_on = 0;
        e->find.hl = 0;
        break;
    case KEY_PASTE: {
        size_t n;
        const char *s = term_paste_text(&n);

        edit_paste_text(e, s, n);
        break;
    }
    default:
        /* overwrite mode: over the character under the cursor, and no automatic pairs */
        if (ctrl && k.code == ' ')
            break;          /* Ctrl+Space with no command */
        if (is_printable(k.code) && e->overwrite)
            edit_overtype_cp(e, k.code);
        else if (is_printable(k.code) && !edit_type(e, k.code))
            edit_insert_cp(e, k.code);
        break;
    }
    return 0;
}

/* Does a key that is not a command change the text? Used to refuse it in a read-only document. */
static int modifies(Key k)
{
    if (k.code == KEY_PASTE)
        return 1;
    if (k.mods & (MOD_ALT | MOD_CTRL))
        return 0;
    if (k.code == KEY_ENTER || k.code == KEY_TAB || k.code == 8)
        return 1;
    return k.code == KEY_BACKSPACE || k.code == KEY_DEL || is_printable(k.code);
}

/* ---- selection mode ----------------------------------------------------- */

/* For the terminals where Shift with the arrows does not arrive: Ctrl+Space (or F7) starts it,
 * the movement keys then extend the selection and a few keys like Vim's visual mode act on it. */

static void sm_off(Editor *e, int drop)
{
    e->sel_mode = 0;
    e->sm_g = 0;
    if (drop)
        e->sel_on = 0;
}

/* Line mode: the selection covers whole lines, from the anchor line to the cursor line. */
static void sm_lines(Editor *e)
{
    size_t a = e->sm_ay, c = e->sm_cy, last = e->buf->nlines - 1;

    e->sel_on = 1;
    if (c >= a) {
        e->ay = a;
        e->ax = 0;
        e->cy = c < last ? c + 1 : last;
        e->cx = c < last ? 0 : e->buf->lines[last].len;
    } else {
        e->cy = c;
        e->cx = 0;
        e->ay = a < last ? a + 1 : last;
        e->ax = a < last ? 0 : e->buf->lines[last].len;
    }
}

/* Vim's w: the start of the next word, on the next line past the end of this one. */
static void move_word_start(Editor *e)
{
    Line *l = cur_line(e);
    size_t i = e->cx;

    while (i < l->len && word_at(l, i))
        i = utf8_next(l->s, l->len, i);
    while (i < l->len && !word_at(l, i))
        i = utf8_next(l->s, l->len, i);
    if (i >= l->len && fold_next(e->buf, e->cy) < e->buf->nlines) {
        e->cy = fold_next(e->buf, e->cy);
        l = cur_line(e);
        i = 0;
        while (i < l->len && (l->s[i] == ' ' || l->s[i] == '\t'))
            i++;
    }
    e->cx = i;
}

/* A movement: a key of the cursor (as with Shift) or a Vim letter. Returns 0 if c is not one. */
static int sm_move(Editor *e, Key k)
{
    int vertical = 0, ctrl = (k.mods & MOD_CTRL) != 0;
    Key m = { 0, 0 };

    if (e->sel_mode == 2) {
        e->cy = e->sm_cy;
        e->cx = e->sm_cx;
    }
    switch (k.code) {
    case KEY_UP: case KEY_DOWN: case KEY_LEFT: case KEY_RIGHT:
    case KEY_HOME: case KEY_END: case KEY_PGUP: case KEY_PGDN:
        m = k;
        break;
    case 'h': m.code = KEY_LEFT; break;
    case 'l': m.code = KEY_RIGHT; break;
    case 'j': m.code = KEY_DOWN; break;
    case 'k': m.code = KEY_UP; break;
    case '$': m.code = KEY_END; break;
    case 'b': m.code = KEY_LEFT; ctrl = 1; break;
    case 'e': m.code = KEY_RIGHT; ctrl = 1; break;
    case 'G': m.code = KEY_END; ctrl = 1; break;
    case 'g':
        if (!e->sm_g) {
            e->sm_g = 1;
            return 1;
        }
        m.code = KEY_HOME;
        ctrl = 1;
        break;
    case '0':
        e->cx = 0;
        break;
    case '^':
        e->cx = 0;
        move_home(e);
        break;
    case 'w':
        move_word_start(e);
        break;
    default:
        if (e->sel_mode == 2) {
            e->cy = e->sm_cy;
            sm_lines(e);
        }
        return 0;
    }
    e->sm_g = 0;
    if (m.code)
        vertical = handle_plain(e, m, 1, ctrl);
    if (!vertical)
        e->want_col = editor_cursor_col(e);
    if (e->sel_mode == 2) {
        e->sm_cy = e->cy;
        e->sm_cx = e->cx;
        sm_lines(e);
    }
    return 1;
}

static int sm_writable(Editor *e)
{
    if (!e->doc->readonly)
        return 1;
    editor_set_err(e, MSG_TTL_MS, tr("File is read-only (Alt+S to save under another name)"));
    return 0;
}

/* The keys of the selection mode. Returns 1 if the key was used; any other key ends the mode
 * and goes on, with the selection, to the usual commands. */
static int sel_mode_key(Editor *e, Key k)
{
    int cmd;
    const char *id;
    int plain = !(k.mods & (MOD_ALT | MOD_CTRL));

    if (!e->sel_mode)
        return 0;
    if (e->doc != e->sm_doc || !e->sel_on || cur_multi(e)) {
        sm_off(e, 0);
        return 0;
    }
    cmd = k.code == KEY_CMD ? (k.mods >= 0 && (size_t)k.mods < ncommands ? k.mods : -1)
                            : keymap_find(&e->km, k);
    id = cmd >= 0 ? commands[cmd].id : "";
    if (strcmp(id, "select_mode") == 0)
        return 0;
    if (k.code == KEY_ESC && !k.mods) {
        sm_off(e, 1);
        return 1;
    }
    if (strcmp(id, "copy") == 0 || (plain && k.code == 'y')) {
        edit_copy(e);
        edit_sel_collapse(e, 0);
        sm_off(e, 1);
        return 1;
    }
    if (k.code != KEY_CMD && !(k.mods & MOD_ALT) && sm_move(e, k))
        return 1;
    if (plain) {
        switch (k.code) {
        case 'd': case 'x':
            if (sm_writable(e)) {
                buf_undo_close(e->buf);
                edit_cut(e);
                sm_off(e, 1);
            }
            return 1;
        case 'p':
            if (sm_writable(e)) {
                buf_undo_close(e->buf);
                edit_paste(e);
                buf_undo_close(e->buf);
                sm_off(e, 1);
            }
            return 1;
        case KEY_DEL: case KEY_BACKSPACE: case 8:
            if (edit_sel_active(e) && sm_writable(e)) {
                buf_undo_close(e->buf);
                edit_delete(e);
                buf_undo_close(e->buf);
                sm_off(e, 1);
            }
            return 1;
        case 'o': {
            size_t y = e->ay, x = e->ax;

            if (e->sel_mode == 2) {
                y = e->sm_ay;
                e->sm_ay = e->sm_cy;
                e->sm_cy = y;
                e->sm_cx = 0;
                sm_lines(e);
            } else {
                e->ay = e->cy;
                e->ax = e->cx;
                e->cy = y;
                e->cx = x;
            }
            e->want_col = editor_cursor_col(e);
            return 1;
        }
        case 'V':
            if (e->sel_mode == 2) {
                sm_off(e, 1);
            } else {
                e->sel_mode = 2;
                e->sm_ay = e->ay;
                e->sm_cy = e->cy;
                e->sm_cx = e->cx;
                sm_lines(e);
            }
            return 1;
        case 'v':
            if (e->sel_mode == 1) {
                sm_off(e, 1);
            } else {
                e->sel_mode = 1;
                e->cy = e->sm_cy;
                e->cx = e->sm_cx;
            }
            return 1;
        case KEY_ENTER:
            return 1;
        default:
            if (is_printable(k.code)) {
                e->sm_g = 0;
                return 1;       /* a letter must not replace the selection by mistake */
            }
            break;
        }
    }
    sm_off(e, 0);
    return 0;
}

/* Ctrl+Space, F7: starts the selection mode (from the selection there is, if any), or ends it. */
void editor_cmd_select_mode(Editor *e)
{
    if (e->sel_mode) {
        sm_off(e, 1);
        return;
    }
    if (!edit_sel_active(e)) {
        e->sel_on = 1;
        e->ay = e->cy;
        e->ax = e->cx;
    }
    e->sel_mode = 1;
    e->sm_g = 0;
    e->sm_doc = e->doc;
    editor_set_msg(e, MSG_TTL_MS, "%s",
                   tr("Selection mode: the arrows select, Esc ends it"));
}

/* ---- multi-cursor keys -------------------------------------------------- */

typedef struct {
    Key k;
    int shift, ctrl;
} KeyCtx;

static void run_key(Editor *e, void *a, size_t idx)
{
    const KeyCtx *c = a;

    (void)idx;
    if (!handle_plain(e, c->k, c->shift, c->ctrl))
        e->want_col = editor_cursor_col(e);
}

static void cmd_one(Editor *e, void *a, size_t idx)
{
    (void)idx;
    ((const Command *)a)->fn(e);
}

/* Commands that are repeated at every cursor */
static int per_cursor(const char *id)
{
    static const char *const ids[] = {
        "delete_word_left", "delete_word_right", "upper_case", "lower_case", "title_case",
        "line_start", "line_end", "select_home", "select_end",
    };
    size_t i;

    for (i = 0; i < sizeof ids / sizeof ids[0]; i++)
        if (strcmp(id, ids[i]) == 0)
            return 1;
    return 0;
}

static void cut_one(Editor *e, void *a, size_t idx)
{
    (void)a;
    (void)idx;
    if (edit_sel_active(e))
        edit_delete(e);
}

typedef struct {
    const char *text;
    size_t n;
    size_t nlines;
    int split;              /* one line per cursor */
} PasteCtx;

static void paste_one(Editor *e, void *a, size_t idx)
{
    const PasteCtx *p = a;
    const char *s = p->text;
    size_t n = p->n;

    if (p->split) {
        size_t line = 0, i = 0;

        while (line < idx) {
            while (i < p->n && s[i] != '\n')
                i++;
            i++;
            line++;
        }
        s += i;
        n = 0;
        while (i + n < p->n && s[n] != '\n')
            n++;
    }
    edit_paste_text(e, s, n);
}

static void multi_paste(Editor *e, const char *text, size_t n)
{
    PasteCtx p;
    size_t i, lines = 1;

    p.text = text;
    p.n = n;
    if (n > 0 && text[n - 1] == '\n')
        p.n = n - 1;            /* a whole-line copy ends with a newline of its own */
    for (i = 0; i < p.n; i++)
        if (text[i] == '\n')
            lines++;
    p.nlines = lines;
    p.split = lines == cur_count(e);
    cur_each(e, paste_one, &p);
    buf_undo_close(e->buf);
}

/* Handles a key while there are several cursors. Returns 1 if it was used;
 * 0 means the key goes on to the normal single-cursor commands (the extra
 * cursors are dropped first, except for the ones that add cursors). */
static int handle_multi(Editor *e, Key k)
{
    int alt = (k.mods & MOD_ALT) != 0, ctrl = (k.mods & MOD_CTRL) != 0;
    int shift = (k.mods & MOD_SHIFT) != 0;
    int cmd = k.code == KEY_CMD ? (k.mods >= 0 && (size_t)k.mods < ncommands ? k.mods : -1)
                                : keymap_find(&e->km, k);
    const char *id = cmd >= 0 ? commands[cmd].id : "";
    KeyCtx c;

    if (strncmp(id, "cursor_", 7) == 0)
        return 0;
    if (per_cursor(id)) {
        cur_each(e, cmd_one, (void *)&commands[cmd]);
        buf_undo_close(e->buf);
        return 1;
    }
    if (strcmp(id, "copy") == 0 || strcmp(id, "cut") == 0) {
        size_t n;
        char *t = cur_selected_text(e, &n);
        int cut = id[1] == 'u';

        if (t) {
            edit_store_clip(e, t, n, cut ? tr("Cut text") : tr("Copied"));
            if (cut) {
                cur_each(e, cut_one, NULL);
                buf_undo_close(e->buf);
            }
            return 1;
        }
    }
    if (strcmp(id, "paste") == 0 || k.code == KEY_PASTE) {
        if (k.code == KEY_PASTE) {
            size_t n;
            const char *s = term_paste_text(&n);

            multi_paste(e, s, n);
            return 1;
        }
        {
            const ClipEntry *ce = clip_get(&e->clip, 0);

            if (ce) {
                multi_paste(e, ce->text, ce->n);
                return 1;
            }
        }
    }
    if (cmd < 0 && !alt && (!ctrl || k.code == KEY_LEFT || k.code == KEY_RIGHT ||
                            k.code == KEY_UP || k.code == KEY_DOWN || k.code == KEY_HOME ||
                            k.code == KEY_END)) {
        switch (k.code) {
        case KEY_ENTER: case KEY_BACKSPACE: case 8: case KEY_DEL: case KEY_TAB:
        case KEY_UP: case KEY_DOWN: case KEY_LEFT: case KEY_RIGHT:
        case KEY_HOME: case KEY_END: case KEY_PGUP: case KEY_PGDN:
            break;
        default:
            if (!is_printable(k.code))
                goto collapse;
        }
        c.k = k;
        c.shift = shift;
        c.ctrl = ctrl;
        cur_each(e, run_key, &c);
        if (!is_typing(k))
            buf_undo_close(e->buf);
        return 1;
    }
collapse:
    cur_clear(e);
    return 0;
}

/* ---- suggestion popup --------------------------------------------------- */

static void accept_cand(Editor *e)
{
    const Cand *c = &e->comp.v[e->comp.sel];
    char *text = xstrdup(c->text);
    size_t from = e->comp.x, i, ns;
    int snippet = c->kind == CAND_SNIPPET;

    SBuf body = SBUF_INIT;
    const Line *ln = &e->buf->lines[e->cy];
    int call = 0;
    char *fq = NULL;

    /* a class of the project or the library: accepting it may add its "use" */
    if (c->kind == CAND_CLASS && c->sig && e->doc->syn &&
        strncmp(syn_name(e->doc->syn), "PHP", 3) == 0 &&
        (strchr(c->sig, '\\') || strcmp(c->sig, c->text) == 0))
        fq = xstrdup(c->sig);
    /* a call already there ("foo|(") only gets the name */
    if (!snippet && !(e->cx < ln->len && ln->s[e->cx] == '('))
        call = complete_call_body(c, &body);
    complete_close(&e->comp);
    if (call == 1) {
        sbuf_add(&body, "", 1);
        edit_expand_snippet(e, from, body.p, 0, NULL);
        sbuf_free(&body);
        free(text);
        free(fq);
        return;
    }
    if (call == 2) {
        edit_replace_word(e, from, body.p, body.len);
        if (e->cx > 0)
            e->cx--;                    /* between the parentheses */
        sbuf_free(&body);
        free(text);
        free(fq);
        return;
    }
    if (snippet) {
        const Snip *sd = snip_for(e->doc->syn ? syn_name(e->doc->syn) : NULL, e->doc->buf.path,
                                  &ns);

        for (i = 0; i < ns; i++)
            if (strcmp(sd[i].name, text) == 0) {
                edit_expand_snippet(e, from, sd[i].body, sd[i].vsc, NULL);
                free(text);
                free(fq);
                return;
            }
    }
    edit_replace_class(e, from, text, strlen(text), fq);
    free(fq);
    free(text);
}

/* Accepting inside a snippet session: keep the current stop's length right (a new snippet
 * from the choice replaces the session; a changed line count ends it). */
/* What accepting the highlighted candidate must add to the file, if it is a symbol of the standard
 * library the file does not have yet. */
typedef struct {
    int kind;               /* 0 nothing, 1 C include, 2 Python import, 3 Python from-import,
                               4 JS/TS default import, 5 JS/TS named import, 6 C local include,
                               7 Python import from a module of the project,
                               8 PHP use of the class before ::, 9 PHP require_once,
                               10 PHP use function / use const, 11 Go import, 12 Rust use,
                               13 Java import, 14 C# using */
    char mod[256];          /* the header, or the module */
    char name[64];          /* the imported name (from-import) */
} Needs;

/* True if the document assigns or defines name somewhere in its first lines: then a word before a
 * dot is a variable and not a module. */
static int py_shadowed(const Buffer *b, const char *name)
{
    size_t y, nl = strlen(name), lim = b->nlines < 2000 ? b->nlines : 2000;

    for (y = 0; y < lim; y++) {
        const Line *l = &b->lines[y];
        size_t i = 0;

        while (i < l->len && (l->s[i] == ' ' || l->s[i] == '\t'))
            i++;
        if (l->len - i > nl + 2 && memcmp(l->s + i, name, nl) == 0 && l->s[i + nl] == ' ' &&
            l->s[i + nl + 1] == '=' && l->s[i + nl + 2] != '=')
            return 1;
        if (l->len - i > 4 && memcmp(l->s + i, "def ", 4) == 0 && memcmp(l->s + i + 4, name, nl) == 0)
            return 1;
    }
    return 0;
}

static void needs_for(const Editor *e, const Cand *c, Needs *nd)
{
    static const char *const libs[] = { "cpp", "c" };
    const char *lang = e->doc->syn ? syn_name(e->doc->syn) : "";
    const Line *ln = &e->buf->lines[e->cy];
    size_t hl = 0, k;
    int qualified = e->comp.x > 0 && e->comp.x <= ln->len && ln->s[e->comp.x - 1] == '.';

    memset(nd, 0, sizeof *nd);
    if (c->inc && strcmp(lang, "C") == 0) {
        /* a symbol of a header of the project */
        nd->kind = 6;
        snprintf(nd->mod, sizeof nd->mod, "%s", c->inc);
        return;
    }
    if (c->inc && strcmp(lang, "Python") == 0) {
        /* a name a module of the project defines */
        nd->kind = 7;
        snprintf(nd->mod, sizeof nd->mod, "%s", c->inc);
        snprintf(nd->name, sizeof nd->name, "%s", c->text);
        return;
    }
    if (c->inc && (strcmp(lang, "JavaScript") == 0 || strcmp(lang, "TypeScript") == 0)) {
        /* what a module of the project exports; "=" first: its default export */
        int def = c->inc[0] == '=';

        nd->kind = def ? 4 : 5;
        snprintf(nd->mod, sizeof nd->mod, "%s", c->inc + def);
        snprintf(nd->name, sizeof nd->name, "%s", c->text);
        return;
    }
    if (!c->inc && !c->std && qualified && e->comp.sc && (strcmp(lang, "C#") == 0 || strcmp(lang, "Java") == 0)) {
        /* TextUtils.Shout: the class before the dot may be of another namespace or package */
        size_t s = e->comp.x - 1, n;
        char q[64];

        while (s > 0 && (isalnum((unsigned char)ln->s[s - 1]) || ln->s[s - 1] == '_'))
            s--;
        n = e->comp.x - 1 - s;
        if (n > 0 && n < sizeof q && (s == 0 || ln->s[s - 1] != '.') && isupper((unsigned char)ln->s[s])) {
            memcpy(q, ln->s + s, n);
            q[n] = '\0';
            if (sym_project_class(e->comp.sc, (Doc *const *)e->docs, e->ndocs, e->doc, q, nd->mod, sizeof nd->mod)) {
                nd->kind = lang[0] == 'C' ? 14 : 13;
                if (nd->kind == 14 && sym_cs_using_known(e->comp.sc, e->doc, nd->mod))
                    nd->kind = 0;
            }
        }
        if (nd->kind)
            return;
    }
    if (c->inc && strcmp(lang, "C#") == 0) {
        /* a type of another namespace of the project */
        if (!e->comp.sc || !sym_cs_using_known(e->comp.sc, e->doc, c->inc)) {
            nd->kind = 14;
            snprintf(nd->mod, sizeof nd->mod, "%s", c->inc);
        }
        return;
    }
    if (c->inc && strcmp(lang, "Java") == 0) {
        /* a public type of another package of the project */
        nd->kind = 13;
        snprintf(nd->mod, sizeof nd->mod, "%s", c->inc);
        return;
    }
    if (c->inc && strcmp(lang, "Rust") == 0) {
        /* an item of another module of the crate: crate::net::http::Client */
        nd->kind = 12;
        snprintf(nd->mod, sizeof nd->mod, "%s", c->inc);
        return;
    }
    if (c->inc && (strcmp(lang, "PHP") == 0 || strcmp(lang, "PHP/HTML") == 0)) {
        /* "function Ns\\f" / "const Ns\\C": a use; else the path of a file to require */
        if (strncmp(c->inc, "function ", 9) == 0 || strncmp(c->inc, "const ", 6) == 0) {
            size_t w = c->inc[0] == 'f' ? 8 : 5;

            nd->kind = 10;
            snprintf(nd->name, sizeof nd->name, "%.*s", (int)w, c->inc);
            snprintf(nd->mod, sizeof nd->mod, "%s", c->inc + w + 1);
        } else {
            nd->kind = 9;
            snprintf(nd->mod, sizeof nd->mod, "%s", c->inc);
        }
        return;
    }
    if ((strcmp(lang, "PHP") == 0 || strcmp(lang, "PHP/HTML") == 0) && e->comp.x >= 2 &&
        e->comp.x <= ln->len && ln->s[e->comp.x - 1] == ':' && ln->s[e->comp.x - 2] == ':') {
        /* Route::get: the class before :: may not be imported yet */
        size_t s = e->comp.x - 2, n;
        char q[64];

        while (s > 0 && (isalnum((unsigned char)ln->s[s - 1]) || ln->s[s - 1] == '_'))
            s--;
        n = e->comp.x - 2 - s;
        if (n > 0 && n < sizeof q && (s == 0 || (ln->s[s - 1] != '\\' && ln->s[s - 1] != '$')) &&
            isupper((unsigned char)ln->s[s])) {
            memcpy(q, ln->s + s, n);
            q[n] = '\0';
            if (strcmp(q, "self") != 0 && strcmp(q, "static") != 0 && strcmp(q, "parent") != 0 &&
                e->comp.sc && sym_class_fq(e->comp.sc, e->doc, q, nd->mod, sizeof nd->mod) &&
                strchr(nd->mod, '\\'))
                nd->kind = 8;
        }
        return;
    }
    if (!c->std && qualified && strcmp(lang, "Go") == 0 && e->comp.sc) {
        /* store.Open: a package of the module, imported by its path under go.mod */
        size_t s = e->comp.x - 1, n;
        char q[64];

        while (s > 0 && (isalnum((unsigned char)ln->s[s - 1]) || ln->s[s - 1] == '_'))
            s--;
        n = e->comp.x - 1 - s;
        if (n > 0 && n < sizeof q && (s == 0 || ln->s[s - 1] != '.') && isupper((unsigned char)c->text[0])) {
            memcpy(q, ln->s + s, n);
            q[n] = '\0';
            if (sym_go_package(e->comp.sc, e->doc, q, nd->mod, sizeof nd->mod))
                nd->kind = 11;
        }
        return;
    }
    if (!c->std)
        return;
    if (strcmp(lang, "Java") == 0 || strcmp(lang, "C#") == 0) {
        int cs = lang[0] == 'C';
        StdLib *l = std_open(cs ? "cs" : "java");
        const char *h = NULL;

        if (!l)
            return;
        /* Collections.sort: the class before the dot; else the class itself (ArrayList) */
        if (qualified) {
            size_t s = e->comp.x - 1, n;
            char q[64];

            while (s > 0 && (isalnum((unsigned char)ln->s[s - 1]) || ln->s[s - 1] == '_'))
                s--;
            n = e->comp.x - 1 - s;
            if (n > 0 && n < sizeof q && (s == 0 || ln->s[s - 1] != '.') && isupper((unsigned char)ln->s[s])) {
                memcpy(q, ln->s + s, n);
                q[n] = '\0';
                h = std_header(l, q, n, &hl, 1);
            }
        } else if (c->kind == CAND_CLASS) {
            h = std_header(l, c->text, strlen(c->text), &hl, 1);
        }
        if (h && hl > 0 && hl < sizeof nd->mod) {
            nd->kind = cs ? 14 : 13;
            snprintf(nd->mod, sizeof nd->mod, "%.*s", (int)hl, h);
            /* C#: a namespace the project already gives (implicit usings, global using) */
            if (cs && e->comp.sc && sym_cs_using_known(e->comp.sc, e->doc, nd->mod))
                nd->kind = 0;
        }
        std_close(l);
        return;
    }
    if (strcmp(lang, "Go") == 0 || strcmp(lang, "Rust") == 0) {
        int go = lang[0] == 'G';
        StdLib *l = std_open(go ? "go" : "rust");
        const char *h = NULL;
        size_t s, n;
        char q[64];

        if (!l)
            return;
        /* fmt.Println, fs::read_to_string, HashMap::new: the package or module before the
         * operator; else the name itself (a package in Go, a type or module in Rust) */
        if (go ? qualified : (e->comp.x >= 2 && e->comp.x <= ln->len && ln->s[e->comp.x - 1] == ':' &&
                             ln->s[e->comp.x - 2] == ':')) {
            s = e->comp.x - (go ? 1 : 2);
            n = s;
            while (s > 0 && (isalnum((unsigned char)ln->s[s - 1]) || ln->s[s - 1] == '_'))
                s--;
            n -= s;
            if (n > 0 && n < sizeof q && (s == 0 || (ln->s[s - 1] != '.' && ln->s[s - 1] != ':'))) {
                memcpy(q, ln->s + s, n);
                q[n] = '\0';
                h = std_header(l, q, n, &hl, 1);
            }
        } else if (c->kind == CAND_CLASS) {
            h = std_header(l, c->text, strlen(c->text), &hl, 1);
            /* in Go only a package is written alone: its types come after it (strings.Builder) */
            if (h && go) {
                const char *sl;
                size_t tl = strlen(c->text);

                for (sl = h + hl; sl > h && sl[-1] != '/'; sl--)
                    ;
                if ((size_t)(h + hl - sl) != tl || memcmp(sl, c->text, tl) != 0)
                    h = NULL;
            }
        }
        if (h && hl > 0 && hl < sizeof nd->mod) {
            nd->kind = go ? 11 : 12;
            snprintf(nd->mod, sizeof nd->mod, "%.*s", (int)hl, h);
        }
        std_close(l);
        return;
    }
    if (strcmp(lang, "Python") == 0) {
        StdLib *l = std_open("py");
        const char *h;

        if (!l)
            return;
        if (qualified) {
            /* os.getcwd: the word before the dot is a module the file may not import yet */
            size_t s = e->comp.x - 1, n;
            char q[64];

            while (s > 0 && (isalnum((unsigned char)ln->s[s - 1]) || ln->s[s - 1] == '_'))
                s--;
            n = e->comp.x - 1 - s;
            if (n > 0 && n < sizeof q && (s == 0 || ln->s[s - 1] != '.')) {
                memcpy(q, ln->s + s, n);
                q[n] = '\0';
                h = std_header(l, q, n, &hl, 0);
                if (h && hl == n && memcmp(h, q, n) == 0 && !py_shadowed(e->buf, q)) {
                    nd->kind = 2;
                    snprintf(nd->mod, sizeof nd->mod, "%s", q);
                }
            }
        } else if (c->kind == CAND_CLASS || c->kind == CAND_PROP) {
            h = std_header(l, c->text, strlen(c->text), &hl, c->kind == CAND_CLASS);
            if (h && hl > 0 && hl < sizeof nd->mod) {
                snprintf(nd->mod, sizeof nd->mod, "%.*s", (int)hl, h);
                if (c->kind == CAND_CLASS) {
                    nd->kind = 3;
                    snprintf(nd->name, sizeof nd->name, "%s", c->text);
                } else if (strcmp(nd->mod, c->text) == 0) {
                    nd->kind = 2;
                }
            }
        }
        std_close(l);
        return;
    }
    if (strcmp(lang, "JavaScript") == 0 || strcmp(lang, "TypeScript") == 0) {
        StdLib *l = std_open("js");
        const char *h;

        if (!l)
            return;
        if (qualified) {
            /* fs.readFile: the word before the dot is a Node module the file may not import yet */
            size_t s = e->comp.x - 1, n;
            char q[64];

            while (s > 0 && (isalnum((unsigned char)ln->s[s - 1]) || ln->s[s - 1] == '_' || ln->s[s - 1] == '$'))
                s--;
            n = e->comp.x - 1 - s;
            if (n > 0 && n < sizeof q && (s == 0 || ln->s[s - 1] != '.')) {
                memcpy(q, ln->s + s, n);
                q[n] = '\0';
                h = std_header(l, q, n, &hl, 1);
                if (h && hl > 1 && h[0] == '=' && hl - 1 < sizeof nd->mod) {
                    nd->kind = 4;
                    snprintf(nd->mod, sizeof nd->mod, "%.*s", (int)hl - 1, h + 1);
                    snprintf(nd->name, sizeof nd->name, "%s", q);
                }
            }
        } else if (c->kind == CAND_CLASS) {
            h = std_header(l, c->text, strlen(c->text), &hl, 1);
            if (h && hl > 0 && hl < sizeof nd->mod) {
                int def = h[0] == '=';

                snprintf(nd->mod, sizeof nd->mod, "%.*s", (int)hl - def, h + def);
                nd->kind = def ? 4 : 5;
                snprintf(nd->name, sizeof nd->name, "%s", c->text);
            }
        }
        std_close(l);
        return;
    }
    if (strcmp(lang, "C") != 0 ||
        (c->kind != CAND_FUNC && c->kind != CAND_CONST && c->kind != CAND_CLASS && c->kind != CAND_PROP))
        return;
    /* a C++ document: the C++ library first (<cstdio>, <vector>), then the C one */
    for (k = sym_is_cxx(e->doc) ? 0 : 1; k < 2 && hl == 0; k++) {
        StdLib *l = std_open(libs[k]);
        const char *h;

        if (!l)
            continue;
        h = std_header(l, c->text, strlen(c->text), &hl, c->kind == CAND_CLASS);
        if (h && hl > 0 && hl < sizeof nd->mod) {
            memcpy(nd->mod, h, hl);
            nd->mod[hl] = '\0';
            nd->kind = 1;
        } else {
            hl = 0;
        }
        std_close(l);
    }
}

/* Accepts the highlighted candidate; a symbol of the standard library also gets the #include or
 * the import it needs, in the same undo step. */
static void complete_accept(Editor *e)
{
    Needs nd;
    char what[400];
    int added = 0;

    needs_for(e, &e->comp.v[e->comp.sel], &nd);
    if (nd.kind) {
        buf_undo_begin(e->buf, e->cy, e->cx);
        e->undo_hold++;
        if (nd.kind == 1 || nd.kind == 6) {
            added = imp_include(e, nd.mod, nd.kind == 6);
            snprintf(what, sizeof what, nd.kind == 6 ? "#include \"%s\"" : "#include <%s>", nd.mod);
        } else if (nd.kind == 2) {
            added = imp_python(e, nd.mod, NULL, 0);
            snprintf(what, sizeof what, "import %s", nd.mod);
        } else if (nd.kind == 11) {
            added = imp_go(e, nd.mod);
            snprintf(what, sizeof what, "import \"%s\"", nd.mod);
        } else if (nd.kind == 12) {
            added = imp_rust(e, nd.mod);
            snprintf(what, sizeof what, "use %s;", nd.mod);
        } else if (nd.kind == 13) {
            added = imp_java(e, nd.mod);
            snprintf(what, sizeof what, "import %s;", nd.mod);
        } else if (nd.kind == 14) {
            added = imp_csharp(e, nd.mod);
            snprintf(what, sizeof what, "using %s;", nd.mod);
        } else if (nd.kind == 9) {
            added = imp_php_require(e, nd.mod);
            snprintf(what, sizeof what, "require_once __DIR__ . '/%s';", nd.mod);
        } else if (nd.kind == 10) {
            added = imp_php_use_fn(e, nd.name, nd.mod);
            snprintf(what, sizeof what, "use %s %s;", nd.name, nd.mod);
        } else if (nd.kind == 8) {
            added = imp_php_use(e, nd.mod);
            snprintf(what, sizeof what, "use %s;", nd.mod);
        } else if (nd.kind == 3 || nd.kind == 7) {
            added = imp_python(e, nd.mod, nd.name, nd.kind == 7);
            snprintf(what, sizeof what, "from %s import %s", nd.mod, nd.name);
        } else {
            added = imp_js(e, nd.mod, nd.name, nd.kind == 4, what, sizeof what);
        }
    }
    accept_cand(e);
    if (nd.kind) {
        e->undo_hold--;
        buf_undo_cursor(e->buf, e->cy, e->cx);
        buf_undo_close(e->buf);
        if (added)
            editor_set_msg(e, MSG_TTL_MS, tr("Added %s"), what);
    }
}

static void accept_in_snippet(Editor *e)
{
    SnipSession old = e->snip;
    size_t y = old.on ? old.stop[old.cur].y : 0, nl = e->buf->nlines;
    size_t len = old.on ? e->buf->lines[y].len : 0;

    complete_accept(e);
    if (old.on && e->snip.on && memcmp(&old, &e->snip, sizeof old) == 0 &&
        snip_adjust(&e->snip, nl, e->buf->nlines, len,
                    y < e->buf->nlines ? e->buf->lines[y].len : 0, e->cy, e->cx))
        edit_snip_mirror(e);
}

/* Keys that belong to an open popup. Returns 1 if the key was used. */
static int handle_complete(Editor *e, Key k)
{
    if (k.mods & (MOD_ALT | MOD_CTRL | MOD_SHIFT))
        return 0;
    /* the items of a choice: the one taken goes in the field, then the next field */
    if (e->comp.choice && (k.code == KEY_ENTER || k.code == KEY_TAB)) {
        char *item = xstrdup(e->comp.v[e->comp.sel].text);

        buf_undo_close(e->buf);
        edit_snip_choose(e, item);
        free(item);
        return 1;
    }
    switch (k.code) {
    case KEY_UP:
        complete_move(&e->comp, -1);
        return 1;
    case KEY_DOWN:
        complete_move(&e->comp, 1);
        return 1;
    case KEY_ENTER:
        /* Enter takes the highlighted candidate (the first one unless moved with the arrows) */
        buf_undo_close(e->buf);
        accept_in_snippet(e);
        return 1;
    case KEY_TAB:
        /* inside a snippet Tab keeps moving between placeholders unless a choice was made */
        if (e->snip.on && !e->comp.picked) {
            complete_close(&e->comp);
            return 0;
        }
        buf_undo_close(e->buf);
        accept_in_snippet(e);
        return 1;
    case KEY_ESC:
        complete_close(&e->comp);
        return 1;
    default:
        return 0;
    }
}

/* After a key was handled: open or refresh the popup while a word is being
 * typed, close it for anything else. */
static void update_complete(Editor *e, Key k)
{
    int word = !(k.mods & (MOD_ALT | MOD_CTRL)) && is_printable(k.code) && cp_is_word(k.code);
    int bs = !(k.mods & (MOD_ALT | MOD_CTRL)) && (k.code == KEY_BACKSPACE || k.code == 8);
    /* the end of a member operator (-> :: .) opens the list of members: complete_open decides */
    int op = !(k.mods & (MOD_ALT | MOD_CTRL)) && (k.code == '>' || k.code == ':' || k.code == '.' || k.code == '\\' ||
                                                  /* env(' and $: the names of the .env variables */
                                                  k.code == '\'' || k.code == '"' || k.code == '`' ||
                                                  k.code == '$' || k.code == '{' || k.code == '[' || k.code == '(');
    /* Markdown: what a line starts with, the folders of a link, from the first character */
    int md = !(k.mods & (MOD_ALT | MOD_CTRL)) && k.code < 0x80 && k.code > ' ' && e->doc->syn &&
             strcmp(syn_name(e->doc->syn), "Markdown") == 0 && strchr("#-*+>|!/.", (int)k.code);

    /* keys already waiting (fast typing, a paste without bracketing) are not worth a scan each */
    if ((word || op || md || (bs && e->comp.on)) && !edit_sel_active(e) && !e->doc->readonly &&
        !cur_multi(e) && e->doc->autosuggest && !term_has_input()) {
        e->comp.min_prefix = (size_t)e->doc->suggest_min;
        complete_open(&e->comp, e->docs, e->ndocs, e->doc, e->cy, e->cx);
    }
    else
        complete_close(&e->comp);
}

static void resize_mode_off(Editor *e)
{
    e->resize_mode = 0;
    e->msg[0] = '\0';
    e->msg_until = 0;
}

/* Arrow keys move the borders of the active pane while the mode lasts. Returns 0 for a key that
 * ends the mode and must be handled as usual. */
static int handle_resize_key(Editor *e, Key k)
{
    int dir = -1;

    if (k.code == KEY_FOCUS_IN || k.code == KEY_FOCUS_OUT || k.code == KEY_MOUSE)
        return 0;
    switch (k.code) {
    case KEY_LEFT: dir = LAYOUT_LEFT; break;
    case KEY_RIGHT: dir = LAYOUT_RIGHT; break;
    case KEY_UP: dir = LAYOUT_UP; break;
    case KEY_DOWN: dir = LAYOUT_DOWN; break;
    default: break;
    }
    if (dir >= 0 && !(k.mods & (MOD_ALT | MOD_CTRL))) {
        if (layout_resize(&e->layout, e->layout.active, dir, (k.mods & MOD_SHIFT) ? 10 : 2) < 0)
            editor_set_msg(e, MSG_TTL_MS, tr("No split in that direction"));
        return 1;
    }
    if (k.code == '=' && !k.mods) {
        layout_equalize(&e->layout);
        return 1;
    }
    resize_mode_off(e);
    return k.code == KEY_ESC || k.code == KEY_ENTER;
}

#define JUMPS_MAX 100

static int doc_alive(const Editor *e, const Doc *d)
{
    size_t i;

    for (i = 0; i < e->ndocs; i++)
        if (e->docs[i] == d)
            return 1;
    return 0;
}

/* Two places that count as one: the same document, a few lines apart. */
static int near_jump(const Doc *d, size_t y, const Doc *d2, size_t y2)
{
    return d == d2 && (y > y2 ? y - y2 : y2 - y) <= 3;
}

/* (d, y, x) at the end of the history; the places after the one gone back to are dropped. */
static void jump_push(Editor *e, Doc *d, size_t y, size_t x)
{
    if (e->jumpi < e->njumps)
        e->njumps = e->jumpi + 1;
    if (e->njumps > 0 && near_jump(e->jumps[e->njumps - 1].doc, e->jumps[e->njumps - 1].y, d, y)) {
        e->jumps[e->njumps - 1].y = y;
        e->jumps[e->njumps - 1].x = x;
    } else {
        if (!e->jumps)
            e->jumps = xmalloc(JUMPS_MAX * sizeof *e->jumps);
        if (e->njumps == JUMPS_MAX) {
            memmove(e->jumps, e->jumps + 1, (JUMPS_MAX - 1) * sizeof *e->jumps);
            e->njumps--;
        }
        e->jumps[e->njumps].doc = d;
        e->jumps[e->njumps].y = y;
        e->jumps[e->njumps].x = x;
        e->njumps++;
    }
    e->jumpi = e->njumps;
}

/* The places of a document that is closed go. */
static void jump_forget(Editor *e, const Doc *d)
{
    size_t i, k = 0, at = e->jumpi;

    for (i = 0; i < e->njumps; i++) {
        if (e->jumps[i].doc == d) {
            if (i < e->jumpi)
                at--;
            continue;
        }
        e->jumps[k++] = e->jumps[i];
    }
    e->njumps = k;
    e->jumpi = at < k ? at : k;
}

void editor_jump_mark(Editor *e)
{
    e->jumped = 1;
}

void editor_jump_from(Editor *e, size_t y, size_t x)
{
    jump_push(e, e->doc, y, x);
}

static void jump_go(Editor *e, size_t i)
{
    Line *l;

    e->jumpi = i;
    switch_doc(e, e->jumps[i].doc);
    buf_undo_close(e->buf);
    e->cy = e->jumps[i].y < e->buf->nlines ? e->jumps[i].y : e->buf->nlines - 1;
    l = &e->buf->lines[e->cy];
    e->cx = e->jumps[i].x <= l->len ? e->jumps[i].x : l->len;
    e->want_col = editor_cursor_col(e);
    e->sel_on = 0;
}

void editor_cmd_jump_back(Editor *e)
{
    if (e->jumpi == e->njumps) {
        if (e->njumps == 0) {
            editor_set_msg(e, MSG_TTL_MS, "%s", tr("No place to go back to"));
            return;
        }
        /* from where the cursor is: forward comes back here */
        jump_push(e, e->doc, e->cy, e->cx);
        e->jumpi = e->njumps - 1;
    } else if (!near_jump(e->jumps[e->jumpi].doc, e->jumps[e->jumpi].y, e->doc, e->cy)) {
        /* moved away from the place gone back to: forward returns to where it is now */
        e->jumps[e->jumpi].doc = e->doc;
        e->jumps[e->jumpi].y = e->cy;
        e->jumps[e->jumpi].x = e->cx;
    }
    if (e->jumpi == 0) {
        editor_set_msg(e, MSG_TTL_MS, "%s", tr("No place to go back to"));
        return;
    }
    jump_go(e, e->jumpi - 1);
}

void editor_cmd_jump_forward(Editor *e)
{
    if (e->jumpi + 1 >= e->njumps) {
        editor_set_msg(e, MSG_TTL_MS, "%s", tr("No place to go forward to"));
        return;
    }
    jump_go(e, e->jumpi + 1);
}

static void handle_key_now(Editor *e, Key k);

/* A key, and the history of the jumps: a command that jumps (editor_jump_mark) or that shows
 * another document records where the cursor was. Not for the commands of the history. */
static void handle_key(Editor *e, Key k)
{
    Doc *d = e->doc;
    size_t y = e->cy, x = e->cx, back = e->jumpi, n = e->njumps;

    if (e->keydepth++ == 0)
        e->jumped = 0;
    handle_key_now(e, k);
    if (--e->keydepth > 0 || (e->jumpi != back || e->njumps != n))
        return;                             /* inside a click, or a command of the history */
    if (!doc_alive(e, d))
        return;                             /* closed: no place to go back to */
    if ((e->jumped && (d != e->doc || y != e->cy || x != e->cx)) || d != e->doc)
        jump_push(e, d, y, x);
}

/* xted --view takes only the keys that read: it scrolls, searches, copies and quits; the
 * others are dropped (1). */
static int viewer_key(Editor *e, Key k)
{
    static const char *const ok[] = { "find", "find_next", "find_prev", "copy", "quit" };
    int cmd = keymap_find(&e->km, k);
    size_t i;

    if ((k.code == 'q' || k.code == 'Q' || k.code == KEY_ESC) && !k.mods) {
        e->quit = 1;
        return 1;
    }
    if (e->doc->hex)
        return editor_hex_viewer_key(e, k);
    if (e->doc->img)
        return editor_img_viewer_key(e, k);
    for (i = 0; cmd >= 0 && i < sizeof ok / sizeof ok[0]; i++)
        if (strcmp(commands[cmd].id, ok[i]) == 0) {
            if (strcmp(ok[i], "quit") == 0)
                e->quit = 1;
            else
                command_run(e, cmd);
            return 1;
        }
    switch (k.code) {
    case ' ':
        if (k.mods)
            return 1;
        k.code = KEY_PGDN;
        handle_plain(e, k, 0, 0);
        return 1;
    case KEY_UP: case KEY_DOWN: case KEY_LEFT: case KEY_RIGHT: case KEY_PGUP: case KEY_PGDN:
    case KEY_HOME: case KEY_END:
        return k.mods & MOD_ALT;
    default:
        return 1;
    }
}

static void handle_key_now(Editor *e, Key k)
{
    /* the start screen goes at the first key or click; the focus events leave it: many
     * terminals report the focus as soon as xted asks for them, at start */
    if (e->intro && k.code != KEY_FOCUS_IN && k.code != KEY_FOCUS_OUT && k.code != KEY_NONE) {
        e->intro = 0;
        render_invalidate(e->render);
    }
    int cmd, mod, vertical;
    int alt = (k.mods & MOD_ALT) != 0, shift = (k.mods & MOD_SHIFT) != 0;
    if (k.code == KEY_MOUSE) {
        MouseEv ev = term_mouse_event();

        mouse_event(e, &ev);
        return;
    }
    /* the editor of the shortcuts waits for a key (to give, to answer, to test) */
    if (editor_keys_mode(e, k))
        return;
    /* the theme editor keeps the keys while it is open */
    if (e->ted && k.code != KEY_FOCUS_IN && k.code != KEY_FOCUS_OUT) {
        editor_ted_key(e, k);
        return;
    }
    if (e->menu.open >= 0) {
        menu_key(e, k);
        return;
    }
    if (e->resize_mode && handle_resize_key(e, k))
        return;
    if (k.code == KEY_FOCUS_IN) {
        on_disk_change(e, e->doc);
        git_refresh_doc(e, e->doc);
        if (e->sidebar_on)
            tree_refresh(&e->tree, NULL);   /* files made elsewhere while away */
        return;
    }
    if (k.code == KEY_FOCUS_OUT)
        return;
    if (e->find.mode != FIND_OFF) {
        find_handle_key(e, k);
        return;
    }
    if (e->picker.on) {
        handle_picker(e, k);
        return;
    }
    if (e->viewer && viewer_key(e, k))
        return;
    if (e->sidebar_on && e->sidebar_focus && handle_tree(e, k))
        return;
    if (e->doc->hex && editor_hex_key(e, k))
        return;
    if (e->doc->img && editor_img_key(e, k))
        return;
    if (e->doc->hexlist && k.code == KEY_ENTER && !k.mods && editor_hex_list_enter(e))
        return;
    if (e->doc->diff_src && k.code == KEY_ENTER && !k.mods && editor_diff_enter(e))
        return;
    if (ai_key(e, k))
        return;
    if (e->doc == e->run.out && !(k.mods & (MOD_ALT | MOD_CTRL))) {
        if (k.code == KEY_ENTER && run_enter(e))
            return;
        if (k.code == KEY_ESC && e->run.on) {
            run_stop(e);
            return;
        }
    }
    if (sel_mode_key(e, k)) {
        complete_close(&e->comp);
        return;
    }
    cmd = k.code == KEY_CMD ? (k.mods >= 0 && (size_t)k.mods < ncommands ? k.mods : -1) : keymap_find(&e->km, k);
    mod = cmd >= 0 ? commands[cmd].modifies : modifies(k);
    if (e->doc->readonly && mod) {
        editor_set_err(e, MSG_TTL_MS, tr("File is read-only (Alt+S to save under another name)"));
        return;
    }
    /* editing a folded line opens it: the edit must not leave the cursor in a fold */
    if (e->buf->folded && mod)
        e->buf->lines[e->cy].fold = 0;

    size_t snip_y = 0, snip_nl = 0, snip_len = 0;

    if (cur_multi(e) && handle_multi(e, k)) {
        e->want_col = editor_cursor_col(e);
        complete_close(&e->comp);
        return;
    }
    if (e->comp.on && handle_complete(e, k)) {
        e->want_col = editor_cursor_col(e);
        return;
    }
    if (e->snip.on) {
        if (alt || (k.mods & MOD_CTRL)) {
            e->snip.on = 0;
        } else if (k.code == KEY_TAB) {
            buf_undo_close(e->buf);
            edit_snip_goto(e, shift ? (e->snip.cur > 0 ? e->snip.cur - 1 : 0) : e->snip.cur + 1);
            e->want_col = editor_cursor_col(e);
            return;
        } else if (k.code == KEY_ESC) {
            e->snip.on = 0;
        }
    }
    if (!is_typing(k))
        buf_undo_close(e->buf);
    if (cmd < 0)
        e->paste_valid = 0;

    if (e->snip.on) {
        snip_y = e->snip.stop[e->snip.cur].y;
        snip_nl = e->buf->nlines;
        snip_len = e->buf->lines[snip_y].len;
    }
    if (cmd >= 0) {
        command_run(e, cmd);
        vertical = 1;               /* command_run settled the wanted column */
    } else if (alt) {
        vertical = 0;               /* an Alt key with no command */
    } else {
        vertical = handle_plain(e, k, shift, (k.mods & MOD_CTRL) != 0);
    }
    if (e->snip.on && snip_adjust(&e->snip, snip_nl, e->buf->nlines, snip_len,
                                  snip_y < e->buf->nlines ? e->buf->lines[snip_y].len : 0,
                                  e->cy, e->cx))
        edit_snip_mirror(e);

    if (!vertical)
        e->want_col = editor_cursor_col(e);
    update_complete(e, k);
}

/* ---- command entry points (the palette and, later, key maps use them) --- */

void editor_cmd_save(Editor *e) { cmd_save(e); }
void editor_cmd_save_as(Editor *e) { cmd_save_as(e); }
void editor_cmd_save_all(Editor *e) { cmd_save_all(e); }
void editor_cmd_open(Editor *e) { cmd_open(e); }
void editor_cmd_new_file(Editor *e) { cmd_new_file(e); }
void editor_cmd_quick_open(Editor *e) { cmd_quick_open(e); }
void editor_cmd_buffers(Editor *e) { cmd_buffers(e); }
void editor_cmd_symbols(Editor *e) { cmd_symbols(e); }
void editor_cmd_close_buffer(Editor *e) { cmd_close_buffer(e); }
void editor_cmd_quit(Editor *e) { cmd_quit(e); }
void editor_cmd_next_buffer(Editor *e) { cycle_doc(e, 1); }
void editor_cmd_prev_buffer(Editor *e) { cycle_doc(e, -1); }

/* Alt+1..Alt+8: the buffer at that place of the tab bar; 0 is the last one (Alt+9). */
static void nth_doc(Editor *e, size_t n)
{
    if (n == 0 && e->ndocs > 0)
        n = e->ndocs;
    if (n == 0 || n > e->ndocs) {
        editor_set_msg(e, MSG_TTL_MS, tr("No buffer %zu"), n);
        return;
    }
    switch_doc(e, e->docs[n - 1]);
}

void editor_cmd_buffer_1(Editor *e) { nth_doc(e, 1); }
void editor_cmd_buffer_2(Editor *e) { nth_doc(e, 2); }
void editor_cmd_buffer_3(Editor *e) { nth_doc(e, 3); }
void editor_cmd_buffer_4(Editor *e) { nth_doc(e, 4); }
void editor_cmd_buffer_5(Editor *e) { nth_doc(e, 5); }
void editor_cmd_buffer_6(Editor *e) { nth_doc(e, 6); }
void editor_cmd_buffer_7(Editor *e) { nth_doc(e, 7); }
void editor_cmd_buffer_8(Editor *e) { nth_doc(e, 8); }
void editor_cmd_buffer_last(Editor *e) { nth_doc(e, 0); }
void editor_cmd_split_v(Editor *e) { cmd_split(e, 1); }
void editor_cmd_split_h(Editor *e) { cmd_split(e, 0); }
void editor_cmd_close_win(Editor *e) { cmd_close_win(e); }
void editor_cmd_next_win(Editor *e) { cmd_cycle_win(e, 1); }
void editor_cmd_prev_win(Editor *e) { cmd_cycle_win(e, -1); }
void editor_cmd_toggle_tree(Editor *e) { cmd_toggle_tree(e); }

void editor_cmd_match(Editor *e)
{
    if (e->match_on) {
        editor_jump_mark(e);
        e->sel_on = 0;
        e->cy = e->my;
        e->cx = e->mx;
    } else {
        editor_set_msg(e, MSG_TTL_MS, tr("No matching bracket"));
    }
}

static void file_edge(Editor *e, int end)
{
    editor_jump_mark(e);
    e->sel_on = 0;
    e->cy = end ? e->buf->nlines - 1 : 0;
    e->cx = end ? cur_line(e)->len : 0;
}

void editor_cmd_file_start(Editor *e) { file_edge(e, 0); }
void editor_cmd_file_end(Editor *e) { file_edge(e, 1); }

void editor_cmd_line_start(Editor *e)
{
    sel_begin(e, 0);
    move_home(e);
}

void editor_cmd_line_end(Editor *e)
{
    sel_begin(e, 0);
    e->cx = cur_line(e)->len;
}

void editor_cmd_select_home(Editor *e)
{
    sel_begin(e, 1);
    move_home(e);
}

void editor_cmd_select_end(Editor *e)
{
    sel_begin(e, 1);
    e->cx = cur_line(e)->len;
}

/* ---- indentation commands ---------------------------------------------- */

/* The user chose the style: it wins over the configuration, .editorconfig and the file. */
static void set_indent(Editor *e, int expand, int width)
{
    Doc *d = e->doc;

    d->man.set = 1;
    d->man.expand = expand;
    d->man.width = width;
    d->man.tabw = 0;
    apply_cfg(e, d);
    render_invalidate(e->render);
    if (expand)
        editor_set_msg(e, MSG_TTL_MS, tr("Indentation: %d spaces"), d->indent_w);
    else
        editor_set_msg(e, MSG_TTL_MS, tr("Indentation: tab (width %d)"), d->tabw);
}

void editor_cmd_indent_tabs(Editor *e) { set_indent(e, 0, 0); }
void editor_cmd_indent_spaces2(Editor *e) { set_indent(e, 1, 2); }
void editor_cmd_indent_spaces4(Editor *e) { set_indent(e, 1, 4); }
void editor_cmd_indent_spaces8(Editor *e) { set_indent(e, 1, 8); }

/* Spaces to tab characters, or the opposite, keeping how the text looks: the tab is drawn as
 * wide as one level of the old indentation. */
static void convert_indent(Editor *e, int to_tabs)
{
    Doc *d = e->doc;
    int level = d->expand_tab ? d->indent_w : d->tabw;
    size_t n = edit_convert_indent(e, to_tabs, (size_t)level);

    d->man.set = 1;
    d->man.expand = !to_tabs;
    d->man.width = to_tabs ? 0 : level;
    d->man.tabw = to_tabs ? level : d->tabw;
    apply_cfg(e, d);
    render_invalidate(e->render);
    editor_set_msg(e, MSG_TTL_MS, to_tabs ? tr("%zu lines: indentation with tabs")
                                          : tr("%zu lines: indentation with spaces"), n);
}

void editor_cmd_indent_to_tabs(Editor *e) { convert_indent(e, 1); }
void editor_cmd_indent_to_spaces(Editor *e) { convert_indent(e, 0); }

void editor_cmd_indent_detect(Editor *e)
{
    Doc *d = e->doc;

    memset(&d->man, 0, sizeof d->man);
    if (detect_indent(d)) {
        apply_cfg(e, d);
        editor_set_msg(e, MSG_TTL_MS, d->expand_tab ? tr("Detected indentation: %d spaces")
                                                    : tr("Detected indentation: tab (%d)"),
                       d->expand_tab ? d->indent_w : d->tabw);
    } else {
        apply_cfg(e, d);
        editor_set_msg(e, MSG_TTL_MS, tr("Indentation not recognised: the settings apply"));
    }
    render_invalidate(e->render);
}

/* The list of the themes: the highlighted one is shown at once (theme_preview), Enter keeps it
 * and Esc goes back to the one in use. */
void editor_cmd_theme(Editor *e)
{
    size_t i, j, n = 0, cur = 0, count = theme_count();

    free(e->theme_list);
    e->theme_list = xmalloc(count * sizeof *e->theme_list);
    picker_open(&e->picker, tr("Theme"));
    e->picker_kind = PK_THEMES;
    for (i = 0; i < count; i++) {
        /* a theme of the user takes the place of one with the same name */
        for (j = i + 1; j < count; j++)
            if (strcmp(theme_get(i)->name, theme_get(j)->name) == 0)
                break;
        if (j < count)
            continue;
        if (i == e->theme_idx % count)
            cur = n;
        e->theme_list[n++] = i;
        picker_add(&e->picker, theme_get(i)->name);
    }
    picker_filter(&e->picker);
    picker_select_item(&e->picker, cur);
}

static void show_theme(Editor *e, size_t idx)
{
    if (e->theme != theme_get(idx)) {
        e->theme = theme_get(idx);
        render_invalidate(e->render);
    }
}

/* While the list of the themes is open the screen has the highlighted one; with nothing to
 * highlight (the query matches no theme) the one in use. */
static void theme_preview(Editor *e)
{
    long idx;

    if (!e->picker.on || e->picker_kind != PK_THEMES)
        return;
    idx = picker_chosen(&e->picker);
    show_theme(e, idx >= 0 ? e->theme_list[idx] : e->theme_idx);
}

static void theme_choose(Editor *e, long idx)
{
    if (idx >= 0 && e->theme_list[idx] != e->theme_idx) {
        e->theme_idx = e->theme_list[idx];
        e->pend |= PEND_THEME;
    }
    show_theme(e, e->theme_idx);
    if (idx >= 0)
        editor_set_msg(e, MSG_TTL_MS, tr("Theme: %s"), e->theme->name);
}

static const char *colors_name(int mode)
{
    return mode == COLOR_TRUE ? "truecolor" : mode == COLOR_256 ? "256" : mode == COLOR_16 ? "16" :
           mode == COLOR_NONE ? "none" : "auto";
}

void editor_colors_label(const Editor *e, char *out, size_t n)
{
    if (e->colors_mode < 0)
        snprintf(out, n, "%s (%s)", tr("auto"), e->color_depth == COLOR_NONE ? tr("none") : colors_name(e->color_depth));
    else
        snprintf(out, n, "%s", e->colors_mode == COLOR_NONE ? tr("none") : colors_name(e->colors_mode));
}

/* auto -> truecolor -> 256 -> 16 -> none -> auto: what the terminal is told to show. */
void editor_cmd_colors(Editor *e)
{
    static const int order[] = { -1, COLOR_TRUE, COLOR_256, COLOR_16, COLOR_NONE };
    size_t i, n = sizeof order / sizeof order[0];
    char lab[64];

    for (i = 0; i < n && order[i] != e->colors_mode; i++)
        ;
    e->colors_mode = order[(i + 1) % n];
    e->color_depth = e->colors_mode < 0 ? theme_detect_depth() : e->colors_mode;
    e->pend |= PEND_COLORS;
    render_invalidate(e->render);
    editor_colors_label(e, lab, sizeof lab);
    editor_set_msg(e, MSG_TTL_MS, tr("Colors: %s"), lab);
}

const char *editor_glyphs_name(int g)
{
    return g == GLYPHS_ASCII ? "ascii" : g == GLYPHS_WINDOWS ? "windows" : "unicode";
}

const char *editor_keybar_name(int k)
{
    return k == KEYBAR_LINE ? "line" : k == KEYBAR_OFF ? "off" : "message";
}

/* Where the keys of the context go: the message row -> a row of their own -> none. */
void editor_cmd_keybar(Editor *e)
{
    e->keybar = (e->keybar + 1) % 3;
    e->pend |= PEND_KEYBAR;
    relayout(e);
    render_invalidate(e->render);
    editor_set_msg(e, MSG_TTL_MS, tr("Key bar: %s"), editor_keybar_name(e->keybar));
}

/* How images are drawn: auto -> kitty -> sixel -> iterm -> blocks -> auto. */
void editor_cmd_images(Editor *e)
{
    char v[64];

    e->gfx.mode = (e->gfx.mode + 1) % (GFX_BLOCKS + 1);
    e->pend |= PEND_IMAGES;
    render_invalidate(e->render);
    editor_images_label(e, v, sizeof v);
    editor_set_msg(e, MSG_TTL_MS, tr("Images: %s"), v);
}

void editor_images_label(const Editor *e, char *out, size_t n)
{
    if (e->gfx.mode == GFX_AUTO && e->gfx.found)
        snprintf(out, n, "auto (%s)", gfx_name(e->gfx.found));
    else
        snprintf(out, n, "%s", gfx_name(e->gfx.mode));
}

/* The symbols of the file browser, the pane borders and the palette: unicode -> windows ->
 * ascii -> unicode. */
void editor_cmd_glyphs(Editor *e)
{
    e->glyphs = (e->glyphs + 1) % 3;
    e->pend |= PEND_GLYPHS;
    render_invalidate(e->render);
    editor_set_msg(e, MSG_TTL_MS, tr("Glyphs: %s"), editor_glyphs_name(e->glyphs));
}

void editor_cmd_redraw(Editor *e)
{
    render_invalidate(e->render);
}

/* Where the language in use comes from, for the palette: the catalog file (with ~ for the home
 * folder, cut at the front if long), or "built in" for English. */
static void lang_label(char *out, size_t n)
{
    const char *path = i18n_path(), *home = getenv("HOME");
    char tmp[PATH_MAX];
    size_t hl = home ? strlen(home) : 0, len;

    if (!path) {
        snprintf(out, n, "%s", tr("built in"));
        return;
    }
    if (hl > 1 && strncmp(path, home, hl) == 0 && path[hl] == '/')
        snprintf(tmp, sizeof tmp, "~%s", path + hl);
    else
        snprintf(tmp, sizeof tmp, "%s", path);
    len = strlen(tmp);
    if (len > 44) {
        const char *cut = strchr(tmp + len - 43, '/');

        snprintf(out, n, "\xe2\x80\xa6%.60s", cut ? cut : tmp + len - 43);
    } else {
        snprintf(out, n, "%.60s", tmp);
    }
}

/* Opens the palette with the query typed so far, on the command used last. */
static void palette_open(Editor *e, const char *query)
{
    size_t i, k = 0;
    int g, last = -1;
    char (*val)[24] = xmalloc(ncommands * sizeof *val);
    int *on = xmalloc(ncommands * sizeof *on);

    picker_open(&e->picker, tr("Command"));
    e->picker_kind = PK_COMMANDS;
    free(e->pal);
    e->pal = xmalloc((ncommands + G_COUNT) * sizeof *e->pal);
    e->pal_w1 = e->pal_w2 = e->pal_w3 = 0;
    for (i = 0; i < ncommands; i++) {
        const char *nm = tr(commands[i].name);
        int w = (int)utf8_cols(nm, strlen(nm), strlen(nm), 0);

        char label[100];

        on[i] = command_state(e, (int)i, val[i], sizeof val[i]);
        keymap_label(&e->km, (int)i, label, sizeof label);
        if (commands[i].state != ST_LANG && (int)strlen(label) > e->pal_w3)
            e->pal_w3 = (int)strlen(label);
        if (w > e->pal_w1)
            e->pal_w1 = w;
        w = (int)utf8_cols(val[i], strlen(val[i]), strlen(val[i]), 0);
        if (w > e->pal_w2)
            e->pal_w2 = w;
    }
    /* Item: marker (1 on, 0 off, space none), name, value, shortcut; the last three are cut at
     * the unit separator by the renderer, so they line up in columns. */
    for (i = 0; i < ncommands; i++) {
        char item[260], label[100];

        if (command_hidden(e, (int)i))
            continue;
        g = commands[i].group;
        if (g != last) {
            snprintf(item, sizeof item, "%c%s%s%s", PICKER_HEAD,
                     g == G_SETTINGS ? "" : tr("Actions"), g == G_SETTINGS ? "" : e->glyphs == GLYPHS_ASCII ? " - " : " \xc2\xb7 ",
                     tr(command_groups[g]));
            picker_add(&e->picker, item);
            e->pal[k++] = 0;
            last = g;
        }
        if (commands[i].state == ST_LANG)
            lang_label(label, sizeof label);
        else
            keymap_label(&e->km, (int)i, label, sizeof label);
        snprintf(item, sizeof item, "%c%s\x1f%s\x1f%s", on[i] == 1 ? '1' : on[i] == 0 ? '0' : ' ',
                 tr(commands[i].name), val[i], label);
        picker_add(&e->picker, item);
        e->pal[k++] = i;
    }
    free(val);
    free(on);
    snprintf(e->picker.query, sizeof e->picker.query, "%s", query);
    e->picker.qlen = strlen(e->picker.query);
    picker_filter(&e->picker);
    for (i = 0; i < k; i++)
        if (e->pal[i] == e->pal_last && e->picker.items[i][0] != PICKER_HEAD) {
            picker_select_item(&e->picker, i);
            /* in the middle of the window, not on its last row */
            if (e->picker.sel > PICKER_ROWS / 2) {
                size_t top = e->picker.sel - PICKER_ROWS / 2;

                if (top + PICKER_ROWS > e->picker.nshown)
                    top = e->picker.nshown > PICKER_ROWS ? e->picker.nshown - PICKER_ROWS : 0;
                e->picker.top = top;
            }
            break;
        }
}

void editor_cmd_palette(Editor *e)
{
    palette_open(e, "");
}

void editor_relayout(Editor *e)
{
    relayout(e);
}

void editor_key(Editor *e, Key k)
{
    handle_key(e, k);
}

void editor_cmd_resize_mode(Editor *e)
{
    if (layout_count(&e->layout) < 2) {
        editor_set_msg(e, MSG_TTL_MS, tr("No other pane to resize"));
        return;
    }
    e->resize_mode = 1;
    editor_set_msg(e, 0,
                   tr("Resize: arrows move the border (Shift x10)  = equalize  Esc to exit"));
}

void editor_cmd_equalize(Editor *e)
{
    layout_equalize(&e->layout);
}

void editor_cmd_toggle_mouse(Editor *e)
{
    e->mouse_on = !e->mouse_on;
    e->pend |= PEND_MOUSE;
    term_mouse(e->mouse_on);
    editor_set_msg(e, MSG_TTL_MS, e->mouse_on ? tr("Mouse on") : tr("Mouse off"));
}

/* ---- switches and saving the settings ----------------------------------- */

static void apply_all(Editor *e)
{
    size_t i;

    for (i = 0; i < e->ndocs; i++)
        apply_cfg(e, e->docs[i]);
    render_invalidate(e->render);
}

void editor_cmd_toggle_wrap(Editor *e)
{
    e->doc->man_wrap = e->doc->wrap ? 2 : 1;
    apply_cfg(e, e->doc);
    e->coloff = 0;
    e->rowsub = 0;
    e->want_col = editor_cursor_col(e);
    editor_set_msg(e, MSG_TTL_MS, "%s",
                   e->doc->wrap ? tr("Long lines wrapped") : tr("Long lines not wrapped"));
}

void editor_cmd_toggle_autosuggest(Editor *e)
{
    e->doc->man_sug = e->doc->autosuggest ? 2 : 1;
    apply_cfg(e, e->doc);
    editor_set_msg(e, MSG_TTL_MS, "%s", e->doc->autosuggest ? tr("Autosuggest on") : tr("Autosuggest off"));
}

/* ---- the buffers with no file, kept between sessions (unsaved.h) ------------ */

#define UNSAVED_MS 2000         /* how often what changed in them is written */

/* A buffer kept: no file, not a page of xted's, something in it. */
static int keeps_unsaved(const Doc *d)
{
    return !d->buf.path && !d->scratch && (d->buf.nlines > 1 || d->buf.lines[0].len > 0);
}

void editor_recent_start(Editor *e)
{
    size_t i, pos[2];

    if (e->cfg.recent_files == 0 || e->recent)
        return;
    e->recent = recent_file();
    for (i = 0; i <= e->ndocs; i++) {
        const Doc *d = i < e->ndocs ? e->docs[i] : e->doc;

        if (i < e->ndocs && d == e->doc)
            continue;                       /* the active one last: on top */
        doc_cursor(e, d, pos);
        recent_doc(e, d, pos);
    }
}

/* ~/x for a path under the home. */
static void home_short(const char *path, char *out, size_t n)
{
    const char *home = getenv("HOME");
    size_t hl = home ? strlen(home) : 0;

    if (hl > 1 && strncmp(path, home, hl) == 0 && path[hl] == '/')
        snprintf(out, n, "~%s", path + hl);
    else
        snprintf(out, n, "%s", path);
}

/* The files opened last, newest first: not the one shown, not those gone from the disk. */
void editor_cmd_recent(Editor *e)
{
    Recent all;
    char *cur = e->doc->buf.path ? sys_realpath(e->doc->buf.path, NULL) : NULL;
    size_t i, pos[2];

    if (!e->recent) {
        free(cur);
        editor_set_msg(e, MSG_TTL_MS, "%s", tr("The recent files are not kept (recent_files)"));
        return;
    }
    recent_load(e->recent, &all);
    recent_free(&e->recent_list);
    picker_open(&e->picker, tr("Recent files"));
    e->picker_kind = PK_RECENT;
    e->pal_w1 = 0;
    for (i = 0; i < all.n; i++) {
        const char *p = all.e[i].path, *slash = strrchr(p, '/');
        struct stat st;
        char dir[PATH_MAX];
        SBuf b = SBUF_INIT;
        int w;

        if ((cur && strcmp(cur, p) == 0) || stat(p, &st) != 0 || S_ISDIR(st.st_mode) || !slash)
            continue;
        pos[0] = all.e[i].y;
        pos[1] = all.e[i].x;
        recent_put(&e->recent_list, p, pos);
        /* name, then the folder after a unit separator: in columns, as the list of the buffers */
        sbuf_adds(&b, slash + 1);
        w = (int)utf8_cols(b.p, b.len, b.len, 0);
        e->pal_w1 = w > e->pal_w1 ? w : e->pal_w1;
        sbuf_adds(&b, "\x1f");
        snprintf(dir, sizeof dir, "%.*s", (int)(slash - p > 0 ? slash - p : 1), p);
        {
            char shown[PATH_MAX];

            home_short(dir, shown, sizeof shown);
            sbuf_adds(&b, shown);
        }
        sbuf_add(&b, "", 1);
        picker_add(&e->picker, b.p);
        sbuf_free(&b);
    }
    recent_free(&all);
    free(cur);
    /* recent_put put each at the top: the list is in the order of the items backwards */
    for (i = 0; i < e->recent_list.n / 2; i++) {
        RecentEntry t = e->recent_list.e[i];

        e->recent_list.e[i] = e->recent_list.e[e->recent_list.n - 1 - i];
        e->recent_list.e[e->recent_list.n - 1 - i] = t;
    }
    if (e->picker.nitems == 0) {
        picker_close(&e->picker);
        editor_set_msg(e, MSG_TTL_MS, "%s", tr("No recent files"));
        return;
    }
    picker_filter(&e->picker);
}

/* Opens the recent file idx, at its cursor when it was not open already. */
static void recent_open(Editor *e, size_t idx)
{
    const RecentEntry *r;
    char err[256];
    size_t i;
    int open = 0;
    Doc *d;

    if (idx >= e->recent_list.n)
        return;
    r = &e->recent_list.e[idx];
    for (i = 0; i < e->ndocs; i++)
        if (e->docs[i]->buf.path && same_file(e->docs[i]->buf.path, r->path))
            open = 1;
    buf_undo_close(e->buf);
    d = editor_open_doc(e, r->path, err, sizeof err);
    if (!d) {
        editor_set_err(e, MSG_TTL_MS, "%s: %s", r->path, err);
        return;
    }
    if (!open && d == e->doc) {
        e->cy = r->y < e->buf->nlines ? r->y : e->buf->nlines - 1;
        e->cx = r->x <= e->buf->lines[e->cy].len ? r->x : e->buf->lines[e->cy].len;
        e->want_col = editor_cursor_col(e);
        e->sel_on = 0;
    }
}

void editor_unsaved_start(Editor *e)
{
    UnsavedEntry *v;
    size_t n, i, got = 0;
    Doc *keep = e->doc;
    int keep_ok = !is_blank_doc(keep);
    char err[256];

    if (e->cfg.keep_unsaved == 0 || !unsaved_lock())
        return;                             /* another xted keeps them */
    e->unsaved_owner = 1;
    e->unsaved_at = mono_ms() + UNSAVED_MS;
    v = unsaved_read_index(&n);
    for (i = 0; i < n; i++) {
        char *p = unsaved_path(v[i].id);
        Doc *d = doc_new();

        if (!p || doc_load(d, p, err, sizeof err) < 0 || d->buf.is_new) {
            doc_free(d);
            free(p);
            continue;
        }
        free(p);
        free(d->buf.path);
        d->buf.path = NULL;                 /* a buffer with no file again, to be saved */
        d->buf.modified = 1;
        d->unsaved_id = v[i].id;
        d->unsaved_gen = d->buf.gen;
        d->last.cy = v[i].y < d->buf.nlines ? v[i].y : d->buf.nlines - 1;
        d->last.cx = v[i].x <= d->buf.lines[d->last.cy].len ? v[i].x : 0;
        d->last.rowoff = v[i].rowoff <= d->last.cy ? v[i].rowoff : d->last.cy;
        install_doc(e, d);
        got++;
    }
    free(v);
    /* the file of the command line (or of the session) stays the one shown */
    if (got && keep_ok)
        editor_activate(e, keep);
    if (got)
        editor_set_msg(e, MSG_TTL_MS, tr("%zu unsaved buffers restored"), got);
}

void editor_unsaved_sync(Editor *e, int force)
{
    UnsavedEntry *v;
    SBuf idx = SBUF_INIT;
    size_t n = 0, i, k;

    if (!force && mono_ms() < e->unsaved_at)
        return;
    e->unsaved_at = mono_ms() + UNSAVED_MS;
    editor_store_view(e);
    for (i = 0; i < e->ndocs && !e->rec_done; i++)
        rec_sync(e, e->docs[i], force);
    if (!e->unsaved_owner)
        return;
    v = xmalloc((e->ndocs + 1) * sizeof *v);
    for (i = 0; i < e->ndocs; i++) {
        Doc *d = e->docs[i];

        if (!keeps_unsaved(d)) {
            d->unsaved_id = 0;              /* saved with a name, or emptied: its file goes */
            continue;
        }
        if (!d->unsaved_id) {
            unsigned id = 1;

            /* the smallest number no buffer has */
            for (k = 0; k < e->ndocs; k++)
                if (e->docs[k]->unsaved_id == id) {
                    id++;
                    k = (size_t)-1;
                }
            d->unsaved_id = id;
            d->unsaved_gen = d->buf.gen + 1;
        }
        if (d->unsaved_gen != d->buf.gen) {
            size_t tn, last = d->buf.nlines - 1;
            char *t = buf_get_range(&d->buf, 0, 0, last, d->buf.lines[last].len, &tn);

            if (unsaved_write(d->unsaved_id, t, tn) == 0)
                d->unsaved_gen = d->buf.gen;
            free(t);
        }
        v[n].id = d->unsaved_id;
        v[n].y = d->last.cy;
        v[n].x = d->last.cx;
        v[n].rowoff = d->last.rowoff;
        sbuf_addf(&idx, "%u %zu %zu %zu\n", v[n].id, v[n].y, v[n].x, v[n].rowoff);
        n++;
    }
    sbuf_add(&idx, "", 1);
    /* the index (and the files of the buffers that are no more) when something changed */
    if ((!e->unsaved_idx || strcmp(e->unsaved_idx, idx.p) != 0) && unsaved_write_index(v, n) == 0) {
        free(e->unsaved_idx);
        e->unsaved_idx = sbuf_steal(&idx);
    }
    sbuf_free(&idx);
    free(v);
}

/* ---- copies of the files changed and not saved, for after a crash (recover.h) ----- */

#define RECOVER_MIN_MS 2000     /* the least time between two copies of a file */
#define RECOVER_COST 20         /* and at least so many times what writing the last one took */

/* The generation of what d holds: its bytes in hex, else its text. */
static unsigned long doc_gen(const Doc *d)
{
    return d->hex ? d->hex->gen : d->buf.gen;
}

static int rec_wanted(const Editor *e, const Doc *d)
{
    return e->cfg.recover != 0 && d->buf.path && !d->scratch && !e->viewer && !d->img &&
           !(d->hex && d->hex->big);
}

/* Takes the lock of d's file. An orphan copy of it waits for the question (with ask, else it
 * is left alone); a file another xted has open is said. */
static void rec_attach(Editor *e, Doc *d, int ask)
{
    RecoverInfo ri;

    if (!rec_wanted(e, d) || d->rec_key[0] || recover_key(d->buf.path, d->rec_key) < 0) {
        if (!d->rec_path)
            d->rec_key[0] = '\0';
        return;
    }
    free(d->rec_path);
    d->rec_path = xstrdup(d->buf.path);
    d->rec_copy = 0;
    d->rec_at = 0;
    d->rec_state = REC_NONE;
    if (recover_lock(d->rec_key) < 0) {
        d->rec_state = REC_BUSY;
        editor_set_err(e, MSG_TTL_MS, tr("«%s» is open in another xted too"), doc_base_name(d));
        return;
    }
    if (recover_read(d->rec_key, &ri, NULL, NULL) == 0) {
        d->rec_state = ask ? REC_ASK : REC_HOLD;
        recover_info_free(&ri);
    }
}

/* Lets the lock of d's file go; with drop also its copy, when it is d's own. */
static void rec_detach(Doc *d, int drop)
{
    if (d->rec_key[0] && recover_held(d->rec_key))
        recover_unlock(d->rec_key, drop && d->rec_copy);
    d->rec_key[0] = '\0';
    d->rec_copy = 0;
    d->rec_state = REC_NONE;
    free(d->rec_path);
    d->rec_path = NULL;
}

/* The copy of d as its text is now: written when it changed and enough time went by (force:
 * now), removed when d has no changes. */
static void rec_sync(Editor *e, Doc *d, int force)
{
    RecoverInfo ri;
    size_t tn, last, pos[2];
    char *t;
    long long t0, dt;

    if (!rec_wanted(e, d)) {
        if (d->rec_path)
            rec_detach(d, 1);
        return;
    }
    if (!d->rec_path || strcmp(d->rec_path, d->buf.path) != 0) {
        rec_detach(d, 1);                   /* saved under another name */
        rec_attach(e, d, 0);
    }
    if (d->rec_state == REC_BUSY && recover_lock(d->rec_key) == 0)
        d->rec_state = REC_NONE;            /* the other xted let it go */
    if (d->rec_state != REC_NONE || !d->rec_key[0])
        return;
    if (!d->buf.modified) {
        if (d->rec_copy)
            recover_remove(d->rec_key);
        d->rec_copy = 0;
        return;
    }
    if ((d->rec_copy && d->rec_gen == doc_gen(d)) || (!force && mono_ms() < d->rec_at))
        return;
    doc_cursor(e, d, pos);
    ri.path = d->buf.path;
    ri.when = (long long)time(NULL);
    ri.mtime = d->disk_known ? (long long)d->mtime.tv_sec : -1;
    ri.size = d->disk_known ? (long long)d->size : -1;
    ri.y = pos[0];
    ri.x = pos[1];
    ri.hex = d->hex != NULL;
    t0 = mono_ms();
    if (d->hex) {
        /* the bytes, from the cursor's byte */
        ri.y = d == e->doc ? e->layout.active->view.hoff : d->last.hoff;
        ri.x = 0;
        tn = hex_size(d->hex);
        t = xmalloc(tn + 1);
        tn = hex_read(d->hex, 0, (unsigned char *)t, tn);
    } else {
        last = d->buf.nlines - 1;
        t = buf_get_range(&d->buf, 0, 0, last, d->buf.lines[last].len, &tn);
    }
    if (recover_write(d->rec_key, &ri, t, tn) == 0) {
        d->rec_copy = 1;
        d->rec_gen = doc_gen(d);
    }
    free(t);
    /* a big file on a slow disk: copied less often, so that it never takes much of the time */
    dt = mono_ms() - t0;
    dt *= RECOVER_COST;
    d->rec_at = mono_ms() + (dt > RECOVER_MIN_MS ? dt : RECOVER_MIN_MS);
}

/* Something to write or remove: the loop wakes up for it. */
static int rec_pending(const Editor *e)
{
    size_t i;

    if (e->cfg.recover == 0 || e->rec_done)
        return 0;
    for (i = 0; i < e->ndocs; i++) {
        const Doc *d = e->docs[i];

        if (d->rec_key[0] && d->rec_state == REC_NONE &&
            (d->buf.modified ? !d->rec_copy || d->rec_gen != doc_gen(d) : d->rec_copy))
            return 1;
    }
    return 0;
}

void editor_recover_start(Editor *e)
{
    size_t n = 0;
    char *v = e->cfg.recover != 0 ? recover_orphans(&n) : NULL;

    free(v);
    if (n > 0)
        editor_set_msg(e, MSG_TTL_MS, tr("%zu files to recover: File > Recover files"), n);
}

void editor_recover_offer(Editor *e)
{
    Doc *d = e->doc;
    RecoverInfo ri;
    char q[400], *t, *old;
    size_t n, on;
    int c, changed;

    if (d->rec_state != REC_ASK || e->picker.on || e->menu.open >= 0 || e->prompt_on || e->asking)
        return;
    if (recover_read(d->rec_key, &ri, &t, &n) < 0) {
        d->rec_state = REC_NONE;
        return;
    }
    if (ri.hex != (d->hex != NULL)) {
        /* the copy is of the other view: the file is shown so first, then asked */
        free(t);
        recover_info_free(&ri);
        editor_store_view(e);
        if (!editor_hex_switch(e, d, d->hex == NULL))
            d->rec_state = REC_HOLD;
        return;
    }
    changed = ri.mtime >= 0 && d->disk_known && (ri.mtime != (long long)d->mtime.tv_sec ||
                                                 ri.size != (long long)d->size);
    snprintf(q, sizeof q, tr("Recover the changes to «%s» not saved%s? (y = yes, n = discard, "
                             "Esc = later)"),
             doc_base_name(d), changed ? tr(", the file changed since") : "");
    c = ask(e, q, "sn");
    if (c == 's') {
        d->rec_state = REC_NONE;
        if (d->hex) {
            HexBuf *h = d->hex;
            size_t sz = hex_size(h);
            unsigned char *cur = xmalloc(sz + 1);
            int same = hex_read(h, 0, cur, sz) == n && memcmp(cur, t, n) == 0;

            free(cur);
            if (!same && !d->readonly) {
                hex_close(h);
                hex_replace(h, 0, sz, (const unsigned char *)t, n);
                hex_close(h);
                d->buf.modified = 1;
                d->rec_copy = 1;
                d->rec_gen = 0;
                e->layout.active->view.hoff = ri.y < n ? ri.y : n;
                editor_set_msg(e, MSG_TTL_MS, "%s",
                               tr("Changes recovered: Ctrl+Z goes back to the file"));
            } else {
                recover_remove(d->rec_key);
                editor_set_msg(e, MSG_TTL_MS, "%s", tr("The copy is the same as the file"));
            }
            free(t);
            recover_info_free(&ri);
            return;
        }
        old = doc_text(d, &on);
        if (replace_text(e, d, old, on, t, n)) {
            d->rec_copy = 1;                /* the copy is this xted's now: rewritten, removed */
            d->rec_gen = 0;
            e->cy = ri.y < e->buf->nlines ? ri.y : e->buf->nlines - 1;
            e->cx = ri.x <= cur_line(e)->len ? ri.x : cur_line(e)->len;
            e->want_col = editor_cursor_col(e);
            editor_set_msg(e, MSG_TTL_MS, "%s",
                           tr("Changes recovered: Ctrl+Z goes back to the file"));
        } else {
            recover_remove(d->rec_key);
            editor_set_msg(e, MSG_TTL_MS, "%s", tr("The copy is the same as the file"));
        }
        free(old);
    } else if (c == 'n') {
        d->rec_state = REC_NONE;
        recover_remove(d->rec_key);
        editor_set_msg(e, MSG_TTL_MS, "%s", tr("Copy discarded"));
    } else {
        d->rec_state = REC_HOLD;
        editor_set_msg(e, MSG_TTL_MS, "%s", tr("The copy stays, for the next time"));
    }
    free(t);
    recover_info_free(&ri);
}

/* The list of the orphan copies: name, then its folder and when it was written. */
static void rec_fill(Editor *e, const char *query, size_t sel)
{
    size_t n, i, k = 0;
    char *v = recover_orphans(&n);

    free(e->rec_keys);
    e->rec_keys = NULL;
    picker_open(&e->picker, tr("Recover files"));
    e->picker_kind = PK_RECOVER;
    e->pal_w1 = 0;
    for (i = 0; i < n; i++) {
        RecoverInfo ri;
        const char *slash;
        char dir[PATH_MAX], shown[PATH_MAX], when[32];
        time_t tt;
        struct tm *tm;
        SBuf b = SBUF_INIT;
        int w;

        if (recover_read(v + i * RECOVER_KEY, &ri, NULL, NULL) < 0)
            continue;
        memmove(v + k * RECOVER_KEY, v + i * RECOVER_KEY, RECOVER_KEY);
        k++;
        slash = strrchr(ri.path, '/');
        sbuf_adds(&b, slash ? slash + 1 : ri.path);
        w = (int)utf8_cols(b.p, b.len, b.len, 0);
        e->pal_w1 = w > e->pal_w1 ? w : e->pal_w1;
        sbuf_adds(&b, "\x1f");
        snprintf(dir, sizeof dir, "%.*s", slash ? (int)(slash - ri.path > 0 ? slash - ri.path : 1)
                                                : 1, slash ? ri.path : ".");
        home_short(dir, shown, sizeof shown);
        tt = (time_t)ri.when;
        tm = localtime(&tt);
        if (!tm || !strftime(when, sizeof when, "%Y-%m-%d %H:%M", tm))
            when[0] = '\0';
        sbuf_addf(&b, "%s  %s", when, shown);
        sbuf_add(&b, "", 1);
        picker_add(&e->picker, b.p);
        sbuf_free(&b);
        recover_info_free(&ri);
    }
    e->rec_keys = v;
    if (e->picker.nitems == 0) {
        picker_close(&e->picker);
        editor_set_msg(e, MSG_TTL_MS, "%s", tr("No files to recover"));
        return;
    }
    snprintf(e->picker.query, sizeof e->picker.query, "%s", query);
    e->picker.qlen = strlen(e->picker.query);
    picker_filter(&e->picker);
    if (sel < e->picker.nshown)
        e->picker.sel = sel;
}

void editor_cmd_recover_files(Editor *e)
{
    rec_fill(e, "", 0);
}

/* Opens the file of an orphan copy: its question comes as it is shown (editor_recover_offer). */
static void rec_open(Editor *e, size_t idx)
{
    RecoverInfo ri;
    char err[256];
    Doc *d;

    if (!e->rec_keys || recover_read(e->rec_keys + idx * RECOVER_KEY, &ri, NULL, NULL) < 0)
        return;
    buf_undo_close(e->buf);
    d = editor_open_doc(e, ri.path, err, sizeof err);
    if (!d)
        editor_set_err(e, MSG_TTL_MS, "%s: %s", ri.path, err);
    else if (d->rec_state == REC_HOLD)
        d->rec_state = REC_ASK;             /* open already, the question left for later */
    recover_info_free(&ri);
}

/* Del in the list: the copy chosen goes. */
static void rec_discard(Editor *e)
{
    long idx = picker_chosen(&e->picker);
    char query[PICKER_QMAX];
    size_t sel = e->picker.sel;

    if (idx < 0 || !e->rec_keys)
        return;
    snprintf(query, sizeof query, "%s", e->picker.query);
    /* held for a moment, so that the copy and its lock both go */
    if (recover_lock(e->rec_keys + (size_t)idx * RECOVER_KEY) == 0) {
        recover_remove(e->rec_keys + (size_t)idx * RECOVER_KEY);
        recover_unlock(e->rec_keys + (size_t)idx * RECOVER_KEY, 1);
    }
    rec_fill(e, query, sel > 0 && sel >= e->picker.nshown - 1 ? sel - 1 : sel);
}

/* The documents follow the setting: their locks and copies taken, or let go. */
static void rec_apply(Editor *e)
{
    size_t i;

    for (i = 0; i < e->ndocs; i++) {
        if (e->cfg.recover)
            rec_attach(e, e->docs[i], 1);
        else
            rec_detach(e->docs[i], 1);
    }
}

void editor_cmd_toggle_recover(Editor *e)
{
    e->cfg.recover = e->cfg.recover == 0 ? 1 : 0;
    e->pend |= PEND_RECOVER;
    rec_apply(e);
    editor_set_msg(e, MSG_TTL_MS, "%s", e->cfg.recover ? tr("Crash recovery copies on")
                                                       : tr("Crash recovery copies off"));
}

/* Ins: typed characters go over the ones under the cursor, or are inserted (for the session). */
void editor_cmd_toggle_overwrite(Editor *e)
{
    e->overwrite = !e->overwrite;
    editor_set_msg(e, MSG_TTL_MS, "%s", e->overwrite ? tr("Overwrite mode") : tr("Insert mode"));
}

/* Alt+G, Alt+J: for every document (the configuration may say it per language). */
static void toggle_all(Editor *e, int *man, int on, int pend)
{
    size_t i;

    *man = on ? 2 : 1;
    for (i = 0; i < e->ndocs; i++)
        apply_cfg(e, e->docs[i]);
    e->pend |= pend;
    render_invalidate(e->render);
}

void editor_cmd_toggle_numbers(Editor *e)
{
    toggle_all(e, &e->man_numbers, e->doc->numbers, PEND_NUMBERS);
    editor_set_msg(e, MSG_TTL_MS, "%s", e->man_numbers == 1 ? tr("Line numbers on") : tr("Line numbers off"));
}

void editor_cmd_toggle_invisibles(Editor *e)
{
    toggle_all(e, &e->man_invis, e->doc->invisibles, PEND_INVIS);
    editor_set_msg(e, MSG_TTL_MS, "%s", e->man_invis == 1 ? tr("Invisible characters shown")
                                                         : tr("Invisible characters hidden"));
}

void editor_cmd_toggle_autopair(Editor *e)
{
    e->doc->man_pair = e->doc->autopair ? 2 : 1;
    apply_cfg(e, e->doc);
    editor_set_msg(e, MSG_TTL_MS, "%s", e->doc->autopair ? tr("Auto-pairs on") : tr("Auto-pairs off"));
}

/* The Git marks for the present e->cfg.git: computed again, or cleared. */
static void git_apply(Editor *e, int relay)
{
    size_t i, k;

    for (i = 0; i < e->ndocs; i++) {
        Doc *d = e->docs[i];

        if (e->cfg.git) {
            e->git_off = 0;
            git_refresh_doc(e, d);
        } else {
            for (k = 0; k < d->buf.nlines; k++)
                d->buf.lines[k].git = GIT_NONE;
            d->gutter = 0;
        }
    }
    if (relay)
        relayout(e);
}

void editor_cmd_toggle_git(Editor *e)
{
    e->cfg.git = e->cfg.git == 0 ? 1 : 0;
    e->pend |= PEND_GIT;
    git_apply(e, 1);
    editor_set_msg(e, MSG_TTL_MS, "%s", e->cfg.git ? tr("Git markers on") : tr("Git markers off"));
}

void editor_cmd_toggle_menubar(Editor *e)
{
    e->cfg.menubar = e->cfg.menubar == 0 ? 1 : 0;
    e->pend |= PEND_MENUBAR;
    relayout(e);
    render_invalidate(e->render);
    editor_set_msg(e, MSG_TTL_MS, "%s",
                   e->cfg.menubar ? tr("Menu bar shown (F10 opens it)")
                                  : tr("Menu bar hidden (F10 still opens it)"));
}

void editor_cmd_menu(Editor *e)
{
    menu_open(e, e->menu.open >= 0 ? -1 : menu_last(e));
}

void editor_cmd_toggle_scope(Editor *e)
{
    e->cfg.current_function = e->cfg.current_function == 0 ? 1 : 0;
    e->pend |= PEND_SCOPE;
    e->scope_doc = NULL;
    editor_set_msg(e, MSG_TTL_MS, "%s", e->cfg.current_function ? tr("Current function shown")
                                                              : tr("Current function hidden"));
}

void editor_cmd_help(Editor *e)
{
    Doc *d = NULL;
    SBuf t = SBUF_INIT;
    size_t i, y = 0, x = 0, kw = 0;
    int g, last = -1;
    char label[100], cfg[PATH_MAX + 16];

    for (i = 0; i < e->ndocs; i++)
        if (e->docs[i]->scratch && e->docs[i]->title && strcmp(e->docs[i]->title, "[Help]") == 0)
            d = e->docs[i];
    if (!d) {
        d = doc_new();
        d->title = xstrdup("[Help]");
        d->scratch = 1;
        d->readonly = 1;
        if (e->ndocs == e->docs_cap) {
            e->docs_cap = e->docs_cap ? e->docs_cap * 2 : 8;
            e->docs = xrealloc(e->docs, e->docs_cap * sizeof *e->docs);
        }
        e->docs[e->ndocs++] = d;
    }
    for (i = 0; i < ncommands; i++) {
        keymap_label(&e->km, (int)i, label, sizeof label);
        if (strlen(label) > kw)
            kw = strlen(label);
    }
    if (kw > 30)
        kw = 30;
    sbuf_addf(&t, tr("xted %s: help\n"), XTED_VERSION);
    sbuf_addf(&t, tr("Copyright (C) %s %s, %s license\n"), XTED_YEAR, XTED_AUTHOR, XTED_LICENSE);
    sbuf_addf(&t, "%s   %s\n", XTED_SITE, XTED_REPO);
    sbuf_adds(&t, tr("\nF1 shows this page, Ctrl+W closes it, Ctrl+F searches in it. Every key can be\n"
                     "changed in the [keys] section of the configuration (see Files below).\n"));
    for (i = 0; i < ncommands; i++) {
        g = commands[i].group;
        if (g != last) {
            sbuf_addf(&t, "\n%s\n", tr(command_groups[g]));
            last = g;
        }
        keymap_label(&e->km, (int)i, label, sizeof label);
        sbuf_addf(&t, "  %-*s  %s\n", (int)kw, label, tr(commands[i].name));
    }
    sbuf_addf(&t, "\n%s\n", tr("Search bar"));
#ifdef XTED_NO_REGEX
    sbuf_adds(&t, tr("  Alt+C  match case          Alt+W  whole words\n"
                     "  Up, Down  previous and next match     Enter  keep it     Esc  go back\n"
                     "  Replacing: y replaces, n skips, a replaces all the others, Esc stops.\n"));
#else
    sbuf_adds(&t, tr("  Alt+C  match case          Alt+W  whole words      Alt+R  regular expression\n"
                     "  Up, Down  previous and next match     Enter  keep it     Esc  go back\n"
                     "  Replacing: y replaces, n skips, a replaces all the others, Esc stops.\n"));
#endif
    sbuf_addf(&t, "\n%s\n", tr("File browser (Ctrl+B)"));
    sbuf_adds(&t, tr("  Enter opens; Left closes a folder; Esc goes back to the text.\n"
                     "  Ctrl+N new file and F7 new folder in the selected folder; F2 renames;\n"
                     "  Del deletes a file or an empty folder, after a question.\n"
                     "  It reads the folders again when shown and when the window comes back.\n"));
    sbuf_addf(&t, "\n%s\n", tr("Lists (palette, buffers, symbols, files)"));
    sbuf_adds(&t, tr("  Type to filter; Up, Down, PgUp, PgDn move; Enter chooses; Esc closes.\n"
                     "  In the palette Enter on a setting changes it and leaves the palette open.\n"));
    sbuf_addf(&t, "\n%s\n", tr("Commands to run and filters (Alt+R, Alt+K)"));
    sbuf_adds(&t, tr("  Type a command or choose one: the project's and your own\n"
                     "  ([run], [filters]), then the last ones run. Enter runs, Ctrl+E changes it\n"
                     "  first, Ins keeps it with a name, Del removes it.\n"));
    sbuf_addf(&t, "\n%s\n", tr("Suggestions"));
    sbuf_adds(&t, tr("  They appear while typing: Up and Down choose, Tab or Enter accept, Esc closes.\n"
                     "  Accepting a name of a library or of another file of the project also adds its\n"
                     "  #include, import, use or require. In a snippet Tab goes to the next placeholder.\n"));
    sbuf_addf(&t, "\n%s\n", tr("Hex view (Alt+Shift+H)"));
    sbuf_adds(&t, tr("  The bytes of the file: offset, hex digits, the same as text.\n"
                     "  Tab goes between the hex and the text column; Ins switches between\n"
                     "  overwrite and insert; Del and Backspace delete bytes.\n"
                     "  Ctrl+G goes to an offset (0x1A0, 416, +16), Ctrl+F finds bytes\n"
                     "  (de ad be ef) or a text; Ctrl+C copies the selection as hex digits,\n"
                     "  or as text from the text column. Files over 64 MB are read-only.\n"
                     "  «Compare with…» puts another file beside it, the bytes that differ\n"
                     "  highlighted; F8 and Shift+F8 go to the next and previous difference.\n"));
    sbuf_addf(&t, "\n%s\n", tr("Images"));
    sbuf_adds(&t, tr("  PNG, JPEG, GIF, BMP, ICO and PNM files open as pictures (also from the\n"
                     "  file browser, which shows the one it is on): + and - zoom, 0 fits the\n"
                     "  pane, 1 shows a pixel for each half cell, the arrows and the mouse\n"
                     "  scroll, PgUp and PgDn go to the other images of the folder, Tab\n"
                     "  switches the checkerboard under transparent pixels. In a terminal with\n"
                     "  kitty, Sixel or iTerm2 images the real pixels are drawn (as the images\n"
                     "  setting says).\n"));
    sbuf_addf(&t, "\n%s\n", tr("Mouse"));
    sbuf_adds(&t, tr("  Click moves the cursor, a double click selects a word, a triple click a line;\n"
                     "  dragging selects; Alt+click adds a cursor; the wheel scrolls; dragging a border\n"
                     "  resizes the panes.\n"));
    sbuf_addf(&t, "\n%s\n", tr("Files"));
    snprintf(cfg, sizeof cfg, "%s/config", e->cfgdir ? e->cfgdir : "~/.config/xted");
    sbuf_addf(&t, tr("  Configuration: %s (and .xted in a project)\n"), cfg);
    sbuf_addf(&t, tr("  Language: %s, %s\n"), i18n_name(), i18n_path() ? i18n_path() : tr("built in"));
    sbuf_adds(&t, tr("  Manual: man xted\n"));
    /* the page is made again each time: the keys or the language may have changed */
    if (d->buf.nlines > 1 || d->buf.lines[0].len > 0)
        buf_delete_range(&d->buf, 0, 0, d->buf.nlines - 1, d->buf.lines[d->buf.nlines - 1].len);
    buf_insert_text(&d->buf, &y, &x, t.p, t.len);
    sbuf_free(&t);
    undo_free(&d->buf.undo);
    d->buf.modified = 0;
    editor_activate(e, d);
    e->cy = e->cx = 0;
    e->rowoff = 0;
    e->rowsub = 0;
    render_invalidate(e->render);
}

/* A read-only page of its own (Ctrl+W closes it): the one called title, made again with text. */
Doc *editor_info_page(Editor *e, const char *title, const char *text)
{
    Doc *d = NULL;
    size_t i, y = 0, x = 0;

    for (i = 0; i < e->ndocs; i++)
        if (e->docs[i]->scratch && e->docs[i]->title && strcmp(e->docs[i]->title, title) == 0)
            d = e->docs[i];
    if (!d) {
        d = doc_new();
        d->title = xstrdup(title);
        d->scratch = 1;
        d->readonly = 1;
        if (e->ndocs == e->docs_cap) {
            e->docs_cap = e->docs_cap ? e->docs_cap * 2 : 8;
            e->docs = xrealloc(e->docs, e->docs_cap * sizeof *e->docs);
        }
        e->docs[e->ndocs++] = d;
    }
    if (d->buf.nlines > 1 || d->buf.lines[0].len > 0)
        buf_delete_range(&d->buf, 0, 0, d->buf.nlines - 1, d->buf.lines[d->buf.nlines - 1].len);
    buf_insert_text(&d->buf, &y, &x, text, strlen(text));
    undo_free(&d->buf.undo);
    d->buf.modified = 0;
    editor_activate(e, d);
    e->cy = e->cx = 0;
    e->rowoff = 0;
    e->rowsub = 0;
    render_invalidate(e->render);
    return d;
}

void editor_cmd_about(Editor *e)
{
    SBuf t = SBUF_INIT;

    sbuf_addf(&t, "xted %s\n\n", XTED_VERSION);
    sbuf_adds(&t, tr("A text editor for the terminal, written in C99 with only the POSIX C library.\n\n"));
    sbuf_addf(&t, tr("Copyright (C) %s %s\n"), XTED_YEAR, XTED_AUTHOR);
    sbuf_addf(&t, tr("%s license: free to use, copy, change and distribute, keeping this notice.\n"),
              XTED_LICENSE);
    sbuf_addf(&t, tr("\nSite: %s\nSource code: %s\n"), XTED_SITE, XTED_REPO);
    sbuf_adds(&t, tr("\nCtrl+W closes this page, F1 shows the help.\n"));
    sbuf_add(&t, "", 1);
    editor_info_page(e, "[About]", t.p);
    sbuf_free(&t);
}

void editor_cmd_language(Editor *e)
{
    char codes[16][16];
    size_t n = i18n_available(codes, 16), i, cur = 0;

    for (i = 0; i < n; i++)
        if (strcmp(codes[i], i18n_code()) == 0)
            cur = i;
    i18n_set(codes[(cur + 1) % n]);
    e->pend |= PEND_LANG;
    render_invalidate(e->render);
    editor_set_msg(e, MSG_TTL_MS, tr("Language: %s"), i18n_name());
}

void editor_cmd_toggle_clipboard(Editor *e)
{
    e->clipboard_osc52 = !e->clipboard_osc52;
    e->pend |= PEND_CLIP;
    editor_set_msg(e, MSG_TTL_MS, "%s", e->clipboard_osc52 ? tr("System clipboard on") : tr("System clipboard off"));
}

/* The global settings of the project's .xted: they win over the user's file; with live they also
 * change the editor now (at start), else only e->cfg (after the user's file was read again). */
static void project_globals(Editor *e, int live)
{
    Config c;

    if (!e->proj)
        return;
    config_init(&c);
    config_load_file(&c, e->proj);
    if (c.clipboard >= 0) {
        e->cfg.clipboard = c.clipboard;
        if (live)
            e->clipboard_osc52 = c.clipboard;
    }
    if (c.mouse >= 0) {
        e->cfg.mouse = c.mouse;
        if (live)
            e->mouse_on = c.mouse;
    }
    if (c.colors >= 0) {
        e->cfg.colors = c.colors;
        if (live) {
            e->colors_mode = c.colors;
            e->color_depth = c.colors;
        }
    }
    if (c.glyphs >= 0) {
        e->cfg.glyphs = c.glyphs;
        if (live)
            e->glyphs = c.glyphs;
    }
    if (c.images >= 0) {
        e->cfg.images = c.images;
        if (live)
            e->gfx.mode = c.images;
    }
    if (c.keybar >= 0) {
        e->cfg.keybar = c.keybar;
        if (live && e->keybar != c.keybar) {
            e->keybar = c.keybar;
            relayout(e);
        }
    }
    if (c.current_function >= 0) {
        e->cfg.current_function = c.current_function;
        e->scope_doc = NULL;
    }
    if (c.menubar >= 0 && c.menubar != (e->cfg.menubar != 0)) {
        e->cfg.menubar = c.menubar;
        if (live)
            relayout(e);
    }
    if (c.update_check >= 0)
        e->cfg.update_check = c.update_check;
    if (c.recover >= 0 && c.recover != (e->cfg.recover != 0)) {
        e->cfg.recover = c.recover;
        rec_apply(e);
    }
    if (c.git >= 0) {
        int changed = c.git != (e->cfg.git != 0);

        e->cfg.git = c.git;
        if (live && changed)
            git_apply(e, 0);
    }
    if (c.language[0]) {
        snprintf(e->cfg.language, sizeof e->cfg.language, "%s", c.language);
        if (live)
            i18n_set(c.language);
    }
    if (c.theme[0]) {
        int t = theme_by_name(c.theme);

        if (t >= 0) {
            snprintf(e->cfg.theme, sizeof e->cfg.theme, "%s", c.theme);
            if (live) {
                e->theme_idx = (size_t)t;
                e->theme = theme_get((size_t)t);
            }
        } else {
            char msg[100];

            snprintf(msg, sizeof msg, tr("unknown theme «%s» in .xted"), c.theme);
            config_error(&e->cfg, 0, msg);
        }
    }
    config_free(&c);
}

void editor_load_project(Editor *e)
{
    const Doc *d = e->doc;

    free(e->proj);
    e->proj = cfgsave_find_project(d && d->buf.path && !d->scratch ? d->buf.path : "./.");
    project_globals(e, 1);
}

/* What was changed with commands and could be saved: the keys of the document's language (with the
 * CFG_* bits they stand for) and the global ones, and the same keys of the other open documents
 * (one per language, a language the active document has changes for left out). */
typedef struct {
    Doc *d;
    const char *lang;
    CfgPair lp[6];
    char val[6][16];
    size_t nl;
} OtherLang;

typedef struct {
    CfgPair lp[6], gp[14];          /* gp: one for each PEND_* */
    char val[6][16];
    size_t nl, ng;
    unsigned mask;
    OtherLang more[6];
    size_t nmore;
    unsigned omask;         /* CFG_* of all the other documents */
} Pending;

static void add_lang(CfgPair *lp, char (*val)[16], size_t *n, unsigned *mask, const char *key,
                     const char *v, unsigned bit)
{
    snprintf(val[*n], sizeof val[0], "%s", v);
    lp[*n].key = key;
    lp[*n].value = val[*n];
    (*n)++;
    *mask |= bit;
}

/* The settings of one document that a command changed. */
static void doc_pending(const Doc *d, CfgPair *lp, char (*val)[16], size_t *nl, unsigned *mask)
{
    char num[16];

    if (d->man.set) {
        add_lang(lp, val, nl, mask, "expand_tab", d->man.expand ? "true" : "false", CFG_EXPAND_TAB);
        snprintf(num, sizeof num, "%d", d->man.expand ? d->man.width : d->man.tabw);
        if (d->man.expand && d->man.width > 0)
            add_lang(lp, val, nl, mask, "indent_width", num, CFG_INDENT_WIDTH);
        else if (!d->man.expand && d->man.tabw > 0)
            add_lang(lp, val, nl, mask, "tab_width", num, CFG_TAB_WIDTH);
    }
    if (d->man_sug)
        add_lang(lp, val, nl, mask, "autosuggest", d->man_sug == 1 ? "true" : "false", CFG_AUTOSUGGEST);
    if (d->man_pair)
        add_lang(lp, val, nl, mask, "autopair", d->man_pair == 1 ? "true" : "false", CFG_AUTOPAIR);
    if (d->man_wrap)
        add_lang(lp, val, nl, mask, "wrap", d->man_wrap == 1 ? "true" : "false", CFG_WRAP);
    if (d->man_format[0]) {
        /* longer than the values of val: the document's own text */
        lp[*nl].key = "format";
        lp[(*nl)++].value = d->man_format;
        *mask |= CFG_FORMAT;
    }
}

static void pending_get(const Editor *e, Pending *p)
{
    const char *mine = e->doc->syn ? syn_name(e->doc->syn) : NULL;
    size_t i, k;

    memset(p, 0, sizeof *p);
    doc_pending(e->doc, p->lp, p->val, &p->nl, &p->mask);
    if (e->pend & PEND_THEME) {
        p->gp[p->ng].key = "theme";
        p->gp[p->ng++].value = e->theme->name;
    }
    if (e->pend & PEND_MOUSE) {
        p->gp[p->ng].key = "mouse";
        p->gp[p->ng++].value = e->mouse_on ? "true" : "false";
    }
    if (e->pend & PEND_GIT) {
        p->gp[p->ng].key = "git";
        p->gp[p->ng++].value = e->cfg.git ? "true" : "false";
    }
    if (e->pend & PEND_CLIP) {
        p->gp[p->ng].key = "clipboard";
        p->gp[p->ng++].value = e->clipboard_osc52 ? "true" : "false";
    }
    if (e->pend & PEND_LANG) {
        p->gp[p->ng].key = "language";
        p->gp[p->ng++].value = i18n_code();
    }
    if (e->pend & PEND_COLORS) {
        p->gp[p->ng].key = "colors";
        p->gp[p->ng++].value = colors_name(e->colors_mode);
    }
    if (e->pend & PEND_GLYPHS) {
        p->gp[p->ng].key = "glyphs";
        p->gp[p->ng++].value = editor_glyphs_name(e->glyphs);
    }
    if (e->pend & PEND_KEYBAR) {
        p->gp[p->ng].key = "keybar";
        p->gp[p->ng++].value = editor_keybar_name(e->keybar);
    }
    if (e->pend & PEND_IMAGES) {
        p->gp[p->ng].key = "images";
        p->gp[p->ng++].value = gfx_name(e->gfx.mode);
    }
    if (e->pend & PEND_NUMBERS) {
        p->gp[p->ng].key = "line_numbers";
        p->gp[p->ng++].value = e->man_numbers == 1 ? "on" : "off";
    }
    if (e->pend & PEND_INVIS) {
        p->gp[p->ng].key = "show_invisibles";
        p->gp[p->ng++].value = e->man_invis == 1 ? "on" : "off";
    }
    if (e->pend & PEND_SCOPE) {
        p->gp[p->ng].key = "current_function";
        p->gp[p->ng++].value = e->cfg.current_function ? "on" : "off";
    }
    if (e->pend & PEND_MENUBAR) {
        p->gp[p->ng].key = "menubar";
        p->gp[p->ng++].value = e->cfg.menubar ? "on" : "off";
    }
    if (e->pend & PEND_AICHAT) {
        p->gp[p->ng].key = "ai_chat";
        p->gp[p->ng++].value = e->cfg.ai_side == 1 ? "side" : "below";
    }
    if (e->pend & PEND_UPDATE) {
        p->gp[p->ng].key = "update_check";
        p->gp[p->ng++].value = e->cfg.update_check ? "on" : "off";
    }
    if (e->pend & PEND_RECOVER) {
        p->gp[p->ng].key = "recover";
        p->gp[p->ng++].value = e->cfg.recover ? "on" : "off";
    }
    for (i = 0; i < e->ndocs && p->nmore < 6; i++) {
        Doc *o = e->docs[i];
        const char *lg = o->syn ? syn_name(o->syn) : NULL;
        OtherLang *m = &p->more[p->nmore];
        unsigned mk = 0;
        int dup = 0;

        if (o == e->doc || o->scratch || !lg || (p->nl > 0 && mine && strcmp(lg, mine) == 0))
            continue;
        for (k = 0; k < p->nmore; k++)
            if (strcmp(p->more[k].lang, lg) == 0)
                dup = 1;
        if (dup)
            continue;
        m->nl = 0;
        doc_pending(o, m->lp, m->val, &m->nl, &mk);
        if (m->nl == 0)
            continue;
        m->d = o;
        m->lang = lg;
        p->omask |= mk;
        p->nmore++;
    }
}

/* What a command or the other documents changed is saved: forgets the pending state of a document. */
static void doc_saved(Doc *d, int keep_flags)
{
    d->man.set = 0;
    if (!keep_flags)
        d->man_sug = d->man_pair = 0;
}

static void add_dest(Editor *e, int kind, int lang, const char *path, const char *what, const char *note)
{
    char item[PATH_MAX + 160], shown[PATH_MAX + 2];
    const char *home = getenv("HOME"), *label = kind == DEST_USER ? tr("User") :
                       kind == DEST_PROJECT ? tr("Project") : ".editorconfig";
    size_t hl = home ? strlen(home) : 0;

    if (hl > 1 && strncmp(path, home, hl) == 0 && path[hl] == '/')
        snprintf(shown, sizeof shown, "~%s", path + hl);
    else
        snprintf(shown, sizeof shown, "%s", path);
    /* label, scope, note and path, cut at the unit separator by the renderer into columns (the
     * path last: it is the part that may be cut) */
    if (note[0] == ' ')
        note++;
    snprintf(item, sizeof item, "%s\x1f%s\x1f%s\x1f%s", label, what, note, shown);
    {
        int w1 = (int)strlen(label), w2 = (int)strlen(what), w3 = (int)strlen(note);

        e->pal_w1 = w1 > e->pal_w1 ? w1 : e->pal_w1;
        e->pal_w2 = w2 > e->pal_w2 ? w2 : e->pal_w2;
        e->pal_w3 = w3 > e->pal_w3 ? w3 : e->pal_w3;
    }
    picker_add(&e->picker, item);
    e->dests = xrealloc(e->dests, (e->ndests + 1) * sizeof *e->dests);
    e->dests[e->ndests].kind = kind;
    e->dests[e->ndests].lang = lang;
    e->ndests++;
}

/* The file a .xted of the document's project is (or would be) at; a document without a file
 * counts as being in the current folder. */
static char *project_file(const Doc *d)
{
    const char *path = d->buf.path && !d->scratch ? d->buf.path : "./.";
    char *f = cfgsave_find_project(path), *root;
    size_t n;

    if (f)
        return f;
    root = cfgsave_project_root(path);
    n = strlen(root) + 8;
    f = xmalloc(n);
    snprintf(f, n, "%s/.xted", root);
    free(root);
    return f;
}

/* 1 if the project's .xted already sets one of the global keys about to be saved. */
static int proj_sets_globals(const Editor *e, const Pending *p)
{
    Config c;
    size_t i;
    int r = 0;

    if (!e->proj || !p->ng)
        return 0;
    config_init(&c);
    config_load_file(&c, e->proj);
    for (i = 0; i < p->ng; i++) {
        const char *k = p->gp[i].key;

        if ((strcmp(k, "theme") == 0 && c.theme[0]) || (strcmp(k, "mouse") == 0 && c.mouse >= 0) ||
            (strcmp(k, "git") == 0 && c.git >= 0) || (strcmp(k, "clipboard") == 0 && c.clipboard >= 0) ||
            (strcmp(k, "current_function") == 0 && c.current_function >= 0) ||
            (strcmp(k, "menubar") == 0 && c.menubar >= 0) ||
            (strcmp(k, "recover") == 0 && c.recover >= 0) ||
            (strcmp(k, "update_check") == 0 && c.update_check >= 0) ||
            (strcmp(k, "language") == 0 && c.language[0]) || (strcmp(k, "colors") == 0 && c.colors >= 0) ||
            (strcmp(k, "glyphs") == 0 && c.glyphs >= 0) || (strcmp(k, "keybar") == 0 && c.keybar >= 0) ||
            (strcmp(k, "images") == 0 && c.images >= 0) ||
            (strcmp(k, "line_numbers") == 0 && c.base.line_numbers >= 0) ||
            (strcmp(k, "show_invisibles") == 0 && c.base.invisibles >= 0))
            r = 1;
    }
    config_free(&c);
    return r;
}

/* " + PHP, JS": the languages of the other documents that have changes. */
static void others_note(const Pending *p, char *out, size_t n)
{
    size_t i;

    out[0] = '\0';
    for (i = 0; i < p->nmore; i++)
        snprintf(out + strlen(out), n - strlen(out), "%s%s", i ? ", " : " + ", p->more[i].lang);
}

void editor_cmd_save_settings(Editor *e)
{
    Pending p;
    const Doc *d = e->doc;
    const char *lang = d->syn ? syn_name(d->syn) : NULL;
    const unsigned ec_bits = CFG_TAB_WIDTH | CFG_EXPAND_TAB | CFG_INDENT_WIDTH;
    unsigned u_set = config_lang(&e->cfg, lang).set, p_set = 0;
    int has_path = !d->scratch && d->buf.path != NULL, scope, nscope, over;
    char what[80], note[200], more[80], keys[200] = "", *f;
    const char *ecpath = NULL;
    size_t i;

    pending_get(e, &p);
    if (p.nl == 0 && p.ng == 0 && p.nmore == 0) {
        editor_set_msg(e, MSG_TTL_MS, tr("Nothing to save: change something first (indentation, theme, switches)"));
        return;
    }
    if (has_path) {
        LangCfg pl;

        if (project_lang(d, &pl))
            p_set = pl.set;
    }
    others_note(&p, more, sizeof more);
    over = (p.nl > 0 && (p_set & p.mask)) || proj_sets_globals(e, &p);
    free(e->dests);
    e->dests = NULL;
    e->ndests = 0;
    picker_open(&e->picker, tr("Save where"));
    e->picker_kind = PK_SAVECFG;
    e->pal_w1 = e->pal_w2 = e->pal_w3 = 0;
    nscope = p.nl > 0 && lang ? 2 : 1;
    if (e->cfgdir) {
        size_t n = strlen(e->cfgdir) + 8;

        f = xmalloc(n);
        snprintf(f, n, "%s/config", e->cfgdir);
        for (scope = 0; scope < nscope; scope++) {
            what[0] = '\0';
            if (p.nl > 0)
                snprintf(what, sizeof what, scope ? tr("only %s") : tr("all languages"), lang);
            snprintf(note, sizeof note, "%s%s", over ? tr(" (the project's .xted wins)") : "", more);
            add_dest(e, DEST_USER, scope, f, what, note);
        }
        free(f);
    }
    f = project_file(d);
    for (scope = 0; scope < nscope; scope++) {
        what[0] = '\0';
        if (p.nl > 0)
            snprintf(what, sizeof what, scope ? tr("only %s") : tr("all languages"), lang);
        add_dest(e, DEST_PROJECT, scope, f, what, more);
    }
    free(f);
    if (has_path && (p.mask & ec_bits))
        ecpath = d->buf.path;
    for (i = 0; !ecpath && i < p.nmore; i++)
        if (p.more[i].d->buf.path && (p.omask & ec_bits))
            ecpath = p.more[i].d->buf.path;
    if (ecpath) {
        f = cfgsave_editorconfig_path(ecpath);
        if (has_path && ((u_set | p_set) & p.mask & ec_bits))
            snprintf(note, sizeof note, tr(" (ignored: %s wins)"),
                     p_set & p.mask & ec_bits ? tr("the project's .xted") : tr("the user file"));
        else
            snprintf(note, sizeof note, "%s%s", (p.mask & ~ec_bits) || p.ng ? tr(" (indentation only)") : "",
                     more);
        add_dest(e, DEST_EDITORCONFIG, 0, f, "", note);
        free(f);
    }
    for (i = 0; i < p.nl; i++)
        snprintf(keys + strlen(keys), sizeof keys - strlen(keys), "%s%s", i ? ", " : "", p.lp[i].key);
    for (i = 0; i < p.ng; i++)
        snprintf(keys + strlen(keys), sizeof keys - strlen(keys), "%s%s", p.nl || i ? ", " : "",
                 p.gp[i].key);
    if (p.nmore)
        snprintf(keys + strlen(keys), sizeof keys - strlen(keys), "%s%s", keys[0] ? "," : "", more);
    if (e->ndests == 0) {
        picker_close(&e->picker);
        editor_set_err(e, MSG_TTL_MS, tr("No destination available for these settings"));
        return;
    }
    picker_filter(&e->picker);
    editor_set_msg(e, MSG_TTL_MS, tr("To save: %s"), keys);
}

/* The language sections of the other documents, then the global keys, in a file of our own format. */
static int write_more(const Pending *p, const char *file, char *err, size_t errn)
{
    size_t i;
    int r = 0;

    for (i = 0; r == 0 && i < p->nmore; i++)
        r = cfgsave_write(file, p->more[i].lang, p->more[i].lp, p->more[i].nl, err, errn);
    return r;
}

static void save_settings_to(Editor *e, size_t idx)
{
    Pending p;
    Doc *d = e->doc;
    const SaveDest *dst;
    const char *lang = d->syn ? syn_name(d->syn) : NULL;
    char err[240], file[PATH_MAX + 32], gfile[PATH_MAX + 32], *f = NULL, keys[200] = "";
    int r = 0, git_now = e->cfg.git;
    size_t i;

    if (idx >= e->ndests)
        return;
    dst = &e->dests[idx];
    pending_get(e, &p);
    file[0] = gfile[0] = '\0';
    err[0] = '\0';
    if (dst->kind == DEST_USER) {
        if (!e->cfgdir) {
            editor_set_err(e, MSG_TTL_MS, tr("No configuration folder (HOME is not set)"));
            return;
        }
        snprintf(file, sizeof file, "%s/config", e->cfgdir);
        if (p.nl)
            r = cfgsave_write(file, dst->lang ? lang : NULL, p.lp, p.nl, err, sizeof err);
        if (r == 0)
            r = write_more(&p, file, err, sizeof err);
        if (r == 0 && p.ng)
            r = cfgsave_write(file, NULL, p.gp, p.ng, err, sizeof err);
    } else if (dst->kind == DEST_PROJECT) {
        f = project_file(d);
        snprintf(file, sizeof file, "%s", f);
        free(f);
        /* the global keys go to the .xted read at start, if there is one */
        snprintf(gfile, sizeof gfile, "%s", e->proj ? e->proj : file);
        if (p.nl)
            r = cfgsave_write(file, dst->lang ? lang : NULL, p.lp, p.nl, err, sizeof err);
        if (r == 0)
            r = write_more(&p, file, err, sizeof err);
        if (r == 0 && p.ng)
            r = cfgsave_write(gfile, NULL, p.gp, p.ng, err, sizeof err);
    } else {
        int written = 0, k;
        char of[PATH_MAX + 32];

        if (d->buf.path && !d->scratch && p.nl) {
            k = cfgsave_editorconfig(d->buf.path, p.lp, p.nl, file, sizeof file, err, sizeof err);
            r = k < 0 ? -1 : 0;
            written += k > 0 ? k : 0;
        }
        for (i = 0; r == 0 && i < p.nmore; i++) {
            if (!p.more[i].d->buf.path)
                continue;
            k = cfgsave_editorconfig(p.more[i].d->buf.path, p.more[i].lp, p.more[i].nl, of, sizeof of,
                                     err, sizeof err);
            r = k < 0 ? -1 : 0;
            if (k > 0) {
                written += k;
                if (!file[0])
                    snprintf(file, sizeof file, "%s", of);
            }
        }
        if (r == 0 && written == 0) {
            editor_set_err(e, MSG_TTL_MS, tr(".editorconfig cannot hold these settings"));
            return;
        }
    }
    if (r < 0) {
        editor_set_err(e, MSG_TTL_MS, "%s", err);
        return;
    }
    for (i = 0; i < p.nl; i++)
        if (dst->kind != DEST_EDITORCONFIG || strcmp(p.lp[i].key, "autosuggest") != 0)
            snprintf(keys + strlen(keys), sizeof keys - strlen(keys), "%s%s", keys[0] ? ", " : "",
                     p.lp[i].key);
    doc_saved(d, dst->kind == DEST_EDITORCONFIG);
    for (i = 0; i < p.nmore; i++)
        doc_saved(p.more[i].d, dst->kind == DEST_EDITORCONFIG);
    if (p.nmore) {
        char more[80];

        others_note(&p, more, sizeof more);
        snprintf(keys + strlen(keys), sizeof keys - strlen(keys), "%s", more);
    }
    if (dst->kind == DEST_USER || dst->kind == DEST_PROJECT) {
        for (i = 0; i < p.ng; i++)
            snprintf(keys + strlen(keys), sizeof keys - strlen(keys), "%s%s", keys[0] ? ", " : "",
                     p.gp[i].key);
        if (p.ng)
            e->pend = 0;
    }
    if (dst->kind == DEST_PROJECT && p.ng) {
        free(e->proj);
        e->proj = xstrdup(gfile);
    }
    if (dst->kind == DEST_USER && e->cfgdir) {
        /* the file was written again: read it, keep what the session shows and the project says */
        config_free(&e->cfg);
        config_init(&e->cfg);
        config_load(&e->cfg, e->cfgdir);
        project_globals(e, 0);
        e->cfg.git = git_now;
    }
    apply_all(e);
    editor_set_msg(e, MSG_TTL_MS, tr("Saved in %s: %s"), file, keys);
}

void editor_run(Editor *e)
{
    resize(e);
    term_mouse(e->mouse_on);

    while (!e->quit) {
        Key k;

        editor_recover_offer(e);
        if (next_key(e, &k) < 0)
            break;
        editor_macro_mark(e);
        handle_key(e, k);
    }
}
