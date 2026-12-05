/* The AI on the editor: the "ai =" command of the configuration gets a request on stdin (a file)
 * and its answer, read while it comes like the output of run.c, is a change proposed in a pane
 * of differences ("[AI] proposal": Enter applies it, Esc discards it) or a message of the chat
 * ("[AI]"). */
#include "sys.h"
#include "ai.h"
#include "cursors.h"
#include "edit.h"
#include "editor.h"
#include "cfgsave.h"
#include "fold.h"
#include "i18n.h"
#include "symbols.h"
#include "syntax.h"
#include "picker.h"
#include "utf8.h"
#include "util.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define AI_HIST_MAX 50
/* the lines around the cursor of "fix the error" when no definition holds the cursor */
#define AI_FIX_AROUND 15

static int is_ai_doc(const Editor *e, const Doc *d)
{
    return d && (d == e->ai.chatdoc || d == e->ai.prop || d == e->ai.compose);
}

static void compose_open(Editor *e, int mode, const char *info);

static int doc_open(const Editor *e, const Doc *d)
{
    size_t i;

    for (i = 0; d && i < e->ndocs; i++)
        if (e->docs[i] == d)
            return 1;
    return 0;
}

static char *doc_all(const Doc *d, size_t *n)
{
    const Buffer *b = &d->buf;

    return buf_get_range(b, 0, 0, b->nlines - 1, b->lines[b->nlines - 1].len, n);
}

/* ---- panes ------------------------------------------------------------------ */

static Win *win_of(const Editor *e, const Doc *d)
{
    Win *w[64];
    size_t n = layout_wins(&e->layout, w, 64), i;

    for (i = 0; i < n && i < 64; i++)
        if (w[i]->doc == d)
            return w[i];
    return NULL;
}

static Doc *new_doc(Editor *e, const char *title, const char *lang)
{
    Doc *d = doc_new();

    d->title = xstrdup(title);
    d->scratch = 1;
    d->readonly = 1;
    d->syn = syn_by_name(lang);
    if (e->ndocs == e->docs_cap) {
        e->docs_cap = e->docs_cap ? e->docs_cap * 2 : 8;
        e->docs = xrealloc(e->docs, e->docs_cap * sizeof *e->docs);
    }
    e->docs[e->ndocs++] = d;
    return d;
}

/* Shows d in a pane below the active one (beside it with side), if no pane shows it; focus
 * moves the keys there. */
static void show(Editor *e, Doc *d, int focus, int side)
{
    Win *w = win_of(e, d), *prev = e->layout.active;

    if (w) {
        if (focus && w != prev)
            editor_focus(e, w);
        return;
    }
    if (editor_split_at(e, side, side ? 60 : 55) < 0) {
        if (focus)
            editor_activate(e, d);      /* no room: in this pane */
        return;
    }
    editor_activate(e, d);
    if (!focus)
        editor_focus(e, prev);
    editor_relayout(e);
}

/* Closes the panes that show d (one stays, if it is the last). */
static void hide(Editor *e, Doc *d)
{
    Win *w;

    while ((w = win_of(e, d)) && layout_count(&e->layout) > 1) {
        editor_focus(e, w);
        layout_close(&e->layout, w);
        editor_reload_view(e);
    }
    editor_relayout(e);
}

/* Shows doc d in the active pane, or brings the focus to a pane that shows it. */
static void go_to(Editor *e, Doc *d)
{
    Win *w = win_of(e, d);

    if (w)
        editor_focus(e, w);
    else
        editor_activate(e, d);
}

/* Adds s to the end of d (or puts it in place of its text): the panes at the end follow it. */
static void put(Editor *e, Doc *d, const char *s, size_t n, int replace)
{
    Buffer *b = &d->buf;
    Win *w[64], *mine[64];
    size_t nw, i, k = 0, old = b->nlines, y, x;
    int end[64];
    SBuf c = SBUF_INIT;

    editor_store_view(e);
    nw = layout_wins(&e->layout, w, 64);
    for (i = 0; i < nw && i < 64; i++)
        if (w[i]->doc == d) {
            mine[k] = w[i];
            end[k++] = w[i]->view.cy + 1 >= old;
        }
    for (i = 0; i < n; i++) {
        unsigned char ch = (unsigned char)s[i];

        if (ch == '\n' || ch == '\t' || (ch >= 0x20 && ch != 0x7F))
            sbuf_add(&c, s + i, 1);
    }
    if (replace && (b->nlines > 1 || b->lines[0].len > 0))
        buf_delete_range(b, 0, 0, b->nlines - 1, b->lines[b->nlines - 1].len);
    y = b->nlines - 1;
    x = b->lines[y].len;
    if (c.len > 0)
        buf_insert_text(b, &y, &x, c.p, c.len);
    sbuf_free(&c);
    /* an answer is no edit history, and never unsaved work */
    buf_undo_close(b);
    undo_free(&b->undo);
    b->modified = 0;
    for (i = 0; i < k; i++) {
        View *v = &mine[i]->view;

        if (replace) {
            memset(v, 0, sizeof *v);
        } else if (end[i]) {
            v->cy = b->nlines - 1;
            v->cx = b->lines[v->cy].len;
            v->sel_on = 0;
        }
        if (v->cy >= b->nlines)
            v->cy = b->nlines - 1;
        if (v->cx > b->lines[v->cy].len)
            v->cx = b->lines[v->cy].len;
    }
    if (replace)
        memset(&d->last, 0, sizeof d->last);
    if (e->layout.active->doc == d)
        editor_reload_view(e);
}

/* ---- the request ------------------------------------------------------------ */

static void quote(SBuf *b, const char *s)
{
#ifdef _WIN32
    sbuf_adds(b, "\"");
    sbuf_adds(b, s);
    sbuf_adds(b, "\"");
#else
    sbuf_adds(b, "'");
    for (; *s; s++) {
        if (*s == '\'')
            sbuf_adds(b, "'\\''");
        else
            sbuf_add(b, s, 1);
    }
    sbuf_adds(b, "'");
#endif
}

/* The file of the request, in the state folder (it holds the user's code: not in /tmp). */
static char *tmp_path(void)
{
    const char *state = getenv("XDG_STATE_HOME"), *home = getenv("HOME");
    SBuf b = SBUF_INIT;
    char *base, *app;

    if (state && sys_is_abs(state)) {
        sbuf_adds(&b, state);
    } else if (home && home[0]) {
        sbuf_adds(&b, home);
        sbuf_adds(&b, "/.local/state");
    } else {
        sbuf_adds(&b, ".");
    }
    sbuf_add(&b, "", 1);
    base = sbuf_steal(&b);
    app = app_dir(base);
    sys_mkdir(base, 0700);
    sys_mkdir(app, 0700);
    sbuf_addf(&b, "%s/ai-%ld.txt", app, (long)getpid());
    sbuf_add(&b, "", 1);
    free(base);
    free(app);
    return sbuf_steal(&b);
}

static void drop_tmp(Ai *a)
{
    if (a->tmp) {
        remove(a->tmp);
        free(a->tmp);
        a->tmp = NULL;
    }
}

/* Ends the request at once. */
static void kill_job(Editor *e)
{
    Ai *a = &e->ai;

    if (a->on) {
        shell_close(&a->job);
        a->on = 0;
    }
    drop_tmp(a);
}

static int start(Editor *e, const SBuf *p, int chat)
{
    Ai *a = &e->ai;
    SBuf cmd = SBUF_INIT;
    char err[200];
    FILE *f;
    int ok;

    a->tmp = tmp_path();
    f = fopen(a->tmp, "wb");
    ok = f && fwrite(p->p, 1, p->len, f) == p->len;
    if (f && fclose(f) != 0)
        ok = 0;
    if (!ok) {
        editor_set_err(e, MSG_TTL_MS, tr("Cannot write the request: %s"), a->tmp);
        drop_tmp(a);
        return -1;
    }
    sbuf_adds(&cmd, config_ai_cmd(&e->cfg));
    sbuf_adds(&cmd, " < ");
    quote(&cmd, a->tmp);
    sbuf_add(&cmd, "", 1);
    if (shell_start(&a->job, cmd.p, e->root, err, sizeof err) < 0) {
        editor_set_err(e, MSG_TTL_MS, tr("Cannot start the AI command: %s"), err);
        sbuf_free(&cmd);
        drop_tmp(a);
        return -1;
    }
    sbuf_free(&cmd);
    {
        long m = config_ai_model(&e->cfg);

        snprintf(a->model, sizeof a->model, "%s", m >= 0 ? e->cfg.ai_models[m].name : "");
    }
    a->on = 1;
    a->chat = chat;
    a->stopped = 0;
    a->t0 = mono_ms();
    a->reply.len = 0;
    editor_set_msg(e, 0, "%s", tr("The AI is answering… (Esc in its pane stops it)"));
    return 0;
}

static int models_save(Editor *e);

/* An AI command is set. With none at all, "claude -p" is offered and, if taken, written in the
 * user's configuration as the model "claude". */
static int have_cmd(Editor *e)
{
    if (config_ai_cmd(&e->cfg)[0])
        return 1;
    if (e->cfgdir && editor_ask(e, tr("No AI command is set: use «claude -p» (Claude Code)? "
                                      "(y = yes, n = no)"), "sn") == 's') {
        config_ai_set(&e->cfg, "claude", "claude -p");
        snprintf(e->cfg.ai, sizeof e->cfg.ai, "claude");
        if (models_save(e) == 0)
            editor_set_msg(e, MSG_TTL_MS * 2, "%s",
                           tr("«claude -p» saved in the configuration (AI model… changes it)"));
        return 1;
    }
    editor_set_err(e, MSG_TTL_MS * 2, "%s",
                   tr("No AI command: set «ai =» in the configuration (e.g. ai = claude -p)"));
    return 0;
}

/* The AI command is set and free (a running request is stopped if the user wants). */
static int ready(Editor *e)
{
    if (!have_cmd(e))
        return 0;
    if (e->ai.on) {
        if (editor_ask(e, tr("The AI is answering. Stop it? (y = yes, n = no)"), "sn") != 's')
            return 0;
        e->ai.stopped = 1;
        kill_job(e);
    }
    return 1;
}

static void hist_add(Ai *a, const char *s)
{
    size_t i;

    for (i = 0; i < a->nhist; i++)
        if (strcmp(a->hist[i], s) == 0) {
            free(a->hist[i]);
            memmove(&a->hist[i], &a->hist[i + 1], (a->nhist - i - 1) * sizeof *a->hist);
            a->nhist--;
            break;
        }
    if (a->nhist == AI_HIST_MAX) {
        free(a->hist[0]);
        memmove(&a->hist[0], &a->hist[1], (a->nhist - 1) * sizeof *a->hist);
        a->nhist--;
    }
    a->hist = xrealloc(a->hist, (a->nhist + 1) * sizeof *a->hist);
    a->hist[a->nhist++] = xstrdup(s);
}

/* ---- the part of the text --------------------------------------------------- */

typedef struct {
    size_t *y;
    size_t n, cap;
} Lines;

static void outline_line(void *ctx, int kind, const char *name, const char *sig, size_t y,
                         size_t x)
{
    Lines *l = ctx;

    (void)kind;
    (void)name;
    (void)sig;
    (void)x;
    if (l->n == l->cap) {
        l->cap = l->cap ? l->cap * 2 : 32;
        l->y = xrealloc(l->y, l->cap * sizeof *l->y);
    }
    l->y[l->n++] = y;
}

static int closing(const Line *l)
{
    size_t i = 0;

    while (i < l->len && (l->s[i] == ' ' || l->s[i] == '\t'))
        i++;
    return i < l->len && strchr("})]", l->s[i]);
}

/* The last line of the definition starting at line y (its body may open on the next line). */
static int def_end(Editor *e, size_t y, size_t *last)
{
    Buffer *b = e->buf;
    size_t l;

    if (!fold_range(e->doc->syn, b, y, &l)) {
        if (y + 1 >= b->nlines || !b->lines[y + 1].len || b->lines[y + 1].s[0] != '{' ||
            !fold_range(e->doc->syn, b, y + 1, &l))
            return 0;
    }
    if (l + 1 < b->nlines && closing(&b->lines[l + 1]))
        l++;                            /* the closing bracket */
    *last = l;
    return 1;
}

/* What a change or a question is about: the selection, else the innermost definition that holds
 * the cursor, else the lines around it (around of them on each side). */
static void part_range(Editor *e, size_t around, size_t *y0, size_t *x0, size_t *y1, size_t *x1)
{
    Buffer *b = e->buf;
    Lines defs = { NULL, 0, 0 };
    size_t i, best = (size_t)-1, bl = 0, last;

    if (edit_sel_active(e)) {
        edit_sel_range(e, y0, x0, y1, x1);
        return;
    }
    if (!e->doc->scratch) {
        if (!e->comp.sc)
            e->comp.sc = sym_cache_new();
        sym_budget(e->comp.sc, 0);
        sym_outline(e->comp.sc, e->doc, outline_line, &defs);
    }
    for (i = 0; i < defs.n; i++)
        if (defs.y[i] <= e->cy && (best == (size_t)-1 || defs.y[i] > best) &&
            def_end(e, defs.y[i], &last) && last >= e->cy) {
            best = defs.y[i];
            bl = last;
        }
    free(defs.y);
    if (best == (size_t)-1) {
        best = e->cy > around ? e->cy - around : 0;
        bl = e->cy + around < b->nlines ? e->cy + around : b->nlines - 1;
    }
    *y0 = best;
    *x0 = 0;
    if (bl + 1 < b->nlines) {
        *y1 = bl + 1;
        *x1 = 0;
    } else {
        *y1 = bl;
        *x1 = b->lines[bl].len;
    }
}

/* The last line of a part, as a person counts it (a part up to the start of a line ends above). */
static size_t part_last(size_t y0, size_t y1, size_t x1)
{
    return x1 == 0 && y1 > y0 ? y1 - 1 : y1;
}

static void fill_req(Editor *e, const Doc *d, AiReq *r, char **text)
{
    memset(r, 0, sizeof *r);
    *text = d ? doc_all(d, &r->n) : xstrdup("");
    r->text = *text;
    r->name = d && d->buf.path ? doc_base_name(d) : "";
    r->lang = d && d->syn ? syn_name(d->syn) : "";
    r->ui = i18n_name();
    r->ctx = e->cfg.ai_context > 0 ? (size_t)e->cfg.ai_context : AI_CONTEXT_LINES;
}

/* ---- the proposal ----------------------------------------------------------- */

static void discard(Editor *e)
{
    Doc *p = e->ai.prop, *src = e->ai.src;

    if (!p)
        return;
    hide(e, p);
    editor_close_doc(e, p);             /* ai_doc_removed forgets it */
    if (src && doc_open(e, src) && win_of(e, src))
        editor_focus(e, win_of(e, src));
}

static void change(Editor *e, const char *instr, const char *title, size_t around)
{
    Ai *a = &e->ai;
    size_t y0, x0, y1, x1;
    AiReq r;
    SBuf p = SBUF_INIT, h = SBUF_INIT;
    char *text;

    if (is_ai_doc(e, e->doc) || e->doc->scratch) {
        editor_set_msg(e, MSG_TTL_MS, "%s", tr("The AI works on the text of a file: go to one"));
        return;
    }
    if (e->doc->readonly) {
        editor_set_err(e, MSG_TTL_MS, "%s",
                       tr("File is read-only (Alt+S to save under another name)"));
        return;
    }
    if (!ready(e))
        return;
    if (a->prop)
        discard(e);
    part_range(e, around, &y0, &x0, &y1, &x1);
    free(a->old);
    a->old = buf_get_range(e->buf, y0, x0, y1, x1, &a->oldn);
    fill_req(e, e->doc, &r, &text);
    r.instr = instr;
    r.part = a->old;
    r.pn = a->oldn;
    r.y0 = y0;
    r.y1 = part_last(y0, y1, x1);
    ai_prompt(&r, &p);
    free(text);
    if (start(e, &p, 0) < 0) {
        sbuf_free(&p);
        free(a->old);
        a->old = NULL;
        return;
    }
    sbuf_free(&p);
    a->src = e->doc;
    a->gen = e->buf->gen;
    a->y0 = y0;
    a->x0 = x0;
    a->y1 = y1;
    a->x1 = x1;
    snprintf(a->title, sizeof a->title, "%s", title);
    a->prop = new_doc(e, tr("[AI] proposal"), "Diff");
    sbuf_addf(&h, "@@ %s @@\n", a->title);
    put(e, a->prop, h.p, h.len, 0);
    sbuf_free(&h);
    show(e, a->prop, 1, 0);
}

void editor_ai_change(Editor *e, const char *instr, const char *title)
{
    change(e, instr, title, 0);
}

int editor_ai_apply(Editor *e)
{
    Ai *a = &e->ai;
    Doc *src = a->src;
    Buffer *b;
    size_t y, x, y0 = a->y0, x0 = a->x0, y1 = a->y1, x1 = a->x1, n = a->neun;
    char *neu;

    if (!a->prop)
        return 0;
    if (a->on) {
        editor_set_msg(e, MSG_TTL_MS, "%s", tr("The AI is still answering (Esc stops it)"));
        return 0;
    }
    if (!a->neu) {
        editor_set_msg(e, MSG_TTL_MS, "%s", tr("Nothing to apply"));
        return 0;
    }
    if (!src || !doc_open(e, src)) {
        editor_set_err(e, MSG_TTL_MS, "%s", tr("The file of the proposal was closed"));
        return 0;
    }
    if (src->buf.gen != a->gen) {
        editor_set_err(e, MSG_TTL_MS, "%s", tr("The file changed after the request: ask again"));
        return 0;
    }
    neu = a->neu;
    a->neu = NULL;
    hide(e, a->prop);
    editor_close_doc(e, a->prop);
    go_to(e, src);
    cur_clear(e);
    b = e->buf;
    buf_undo_begin(b, y0, x0);
    if (y0 != y1 || x0 != x1)
        buf_delete_range(b, y0, x0, y1, x1);
    y = y0;
    x = x0;
    if (n > 0)
        buf_insert_text(b, &y, &x, neu, n);
    buf_undo_close(b);
    free(neu);
    /* the new text selected: the next request is about it */
    e->sel_on = y != y0 || x != x0;
    e->ay = y0;
    e->ax = x0;
    e->cy = y;
    e->cx = x;
    if (b->folded)
        fold_reveal(e);
    e->want_col = editor_cursor_col(e);
    editor_set_msg(e, MSG_TTL_MS, "%s", tr("Change applied (Ctrl+Z takes it back)"));
    return 1;
}

/* The answer to a change is complete: the differences it makes. */
static void proposal_done(Editor *e, int code)
{
    Ai *a = &e->ai;
    SBuf d = SBUF_INIT;
    int nl;

    if (!a->prop)
        return;
    if (a->stopped) {
        discard(e);
        editor_set_msg(e, MSG_TTL_MS, "%s", tr("AI stopped"));
        return;
    }
    if (code != 0 || a->reply.len == 0) {
        editor_set_err(e, MSG_TTL_MS * 2, tr("The AI command ended with code %d (its output is "
                                             "in the pane; Esc closes it)"), code);
        return;
    }
    free(a->neu);
    a->neu = ai_code(a->reply.p, a->reply.len, &a->neun);
    /* ends as the part did: with its line end, or within the line */
    nl = a->oldn > 0 && a->old[a->oldn - 1] == '\n';
    if (nl && (a->neun == 0 || a->neu[a->neun - 1] != '\n')) {
        a->neu = xrealloc(a->neu, a->neun + 2);
        a->neu[a->neun++] = '\n';
        a->neu[a->neun] = '\0';
    } else if (!nl) {
        while (a->neun > 0 && a->neu[a->neun - 1] == '\n')
            a->neu[--a->neun] = '\0';
    }
    sbuf_addf(&d, "@@ %s @@\n", a->title);
    ai_diff(a->old, a->oldn, a->neu, a->neun, &d);
    if (d.len > 0 && d.p[d.len - 1] == '\n')
        d.len--;
    put(e, a->prop, d.p, d.len, 1);
    sbuf_free(&d);
    editor_set_msg(e, 0, "%s", tr("Enter applies the change, Esc discards it"));
}

/* ---- the chat --------------------------------------------------------------- */

/* The chat goes beside the text when ai_chat = side and the pane leaves both 40 columns. */
static int chat_side(const Editor *e)
{
    return e->cfg.ai_side == 1 && e->layout.active && e->layout.active->w >= 81;
}

int editor_ai_chat_shown(const Editor *e)
{
    return e->ai.chatdoc && win_of(e, e->ai.chatdoc);
}

/* Moves the open chat beside the text or below it: the pane is made again on the other side,
 * with the chat's cursor and scrolling, and the focus where it was. */
void editor_cmd_ai_chat_side(Editor *e)
{
    Ai *a = &e->ai;
    Win *w = a->chatdoc ? win_of(e, a->chatdoc) : NULL, *prev = e->layout.active, *nw;
    int in_chat = prev->doc == a->chatdoc;    /* else prev is not closed below */
    View v;

    if (!w) {
        editor_set_msg(e, MSG_TTL_MS, "%s", tr("Open the AI chat first (Shift+F2)"));
        return;
    }
    editor_store_view(e);
    v = w->view;
    e->cfg.ai_side = e->cfg.ai_side == 1 ? 0 : 1;
    e->pend |= PEND_AICHAT;
    hide(e, a->chatdoc);
    show(e, a->chatdoc, 1, chat_side(e));
    nw = win_of(e, a->chatdoc);
    if (nw) {
        nw->view = v;
        if (nw == e->layout.active)
            editor_reload_view(e);
    }
    if (!in_chat)
        editor_focus(e, prev);
    editor_relayout(e);
    editor_set_msg(e, MSG_TTL_MS, "%s", e->cfg.ai_side == 1 ? tr("AI chat beside the text")
                                                             : tr("AI chat below the text"));
}

static Doc *chat_doc(Editor *e)
{
    if (!e->ai.chatdoc)
        e->ai.chatdoc = new_doc(e, "[AI]", "Markdown");
    return e->ai.chatdoc;
}

/* A message about the document of the chat; with scope, about the part at its cursor even when
 * nothing is selected. */
static void send(Editor *e, const char *msg, int scope)
{
    Ai *a = &e->ai;
    Doc *c;
    AiReq r;
    SBuf p = SBUF_INIT, t = SBUF_INIT;
    char *text, *part = NULL;
    size_t y0 = 0, x0 = 0, y1 = 0, x1 = 0, pn = 0;

    if (!ready(e))
        return;
    if (!is_ai_doc(e, e->doc) && e->doc != e->run.out)
        a->ctx = e->doc;
    if (!doc_open(e, a->ctx))
        a->ctx = NULL;
    if (a->ctx && a->ctx == e->doc && (edit_sel_active(e) || scope)) {
        part_range(e, 0, &y0, &x0, &y1, &x1);
        part = buf_get_range(e->buf, y0, x0, y1, x1, &pn);
    }
    fill_req(e, a->ctx, &r, &text);
    r.instr = msg;
    r.part = part;
    r.pn = pn;
    r.y0 = y0;
    r.y1 = part_last(y0, y1, x1);
    sbuf_add(&a->conv, "", 1);          /* the conversation as a string */
    a->conv.len--;
    r.conv = a->conv.p;
    ai_prompt(&r, &p);
    free(text);
    free(part);
    c = chat_doc(e);
    show(e, c, 0, chat_side(e));
    if (start(e, &p, 1) < 0) {
        sbuf_free(&p);
        return;
    }
    sbuf_free(&p);
    sbuf_addf(&a->conv, "User: %s\n\n", msg);
    if (c->buf.nlines > 1 || c->buf.lines[0].len > 0)
        sbuf_add(&t, "\n", 1);
    /* the message quoted, every line of it */
    sbuf_adds(&t, "> ");
    for (; *msg; msg++) {
        sbuf_add(&t, msg, 1);
        if (*msg == '\n')
            sbuf_adds(&t, "> ");
    }
    sbuf_adds(&t, "\n\n");
    put(e, c, t.p, t.len, 0);
    sbuf_free(&t);
}

void editor_ai_send(Editor *e, const char *msg)
{
    send(e, msg, 0);
}

static void chat_done(Editor *e, int code)
{
    Ai *a = &e->ai;

    if (a->chatdoc)
        put(e, a->chatdoc, "\n", a->reply.len > 0 && a->reply.p[a->reply.len - 1] == '\n' ? 0 : 1,
            0);
    if (a->stopped) {
        editor_set_msg(e, MSG_TTL_MS, "%s", tr("AI stopped"));
    } else if (code != 0) {
        editor_set_err(e, MSG_TTL_MS * 2, tr("The AI command ended with code %d"), code);
    } else {
        sbuf_adds(&a->conv, "Assistant: ");
        sbuf_add(&a->conv, a->reply.p, a->reply.len);
        sbuf_adds(&a->conv, "\n\n");
        editor_set_msg(e, MSG_TTL_MS, "%s", tr("Enter in the chat: a new message, or on a code "
                                               "block puts it in the file"));
    }
}

/* Enter in the chat: the code block there goes into the file at its cursor; elsewhere, a new
 * message. */
static void chat_enter(Editor *e)
{
    Ai *a = &e->ai;
    Doc *c = a->chatdoc, *dst = a->ctx;
    size_t y0, y1, n;
    char *code;
    Win *w[64];
    size_t nw, i;

    if (!ai_block_at(&c->buf, e->cy, &y0, &y1)) {
        compose_open(e, AI_COMPOSE_CHAT, NULL);
        return;
    }
    if (y1 <= y0) {
        editor_set_msg(e, MSG_TTL_MS, "%s", tr("The code block is empty"));
        return;
    }
    if (!dst || !doc_open(e, dst) || dst->readonly) {
        editor_set_msg(e, MSG_TTL_MS, "%s", tr("No file to put the code in"));
        return;
    }
    code = buf_get_range(&c->buf, y0, 0, y1 - 1, c->buf.lines[y1 - 1].len, &n);
    code = xrealloc(code, n + 2);
    code[n++] = '\n';
    code[n] = '\0';
    /* the file in its pane, else in another pane than the chat's, else in this one */
    if (!win_of(e, dst)) {
        nw = layout_wins(&e->layout, w, 64);
        for (i = 0; i < nw && i < 64; i++)
            if (w[i]->doc != c) {
                editor_focus(e, w[i]);
                break;
            }
    }
    go_to(e, dst);
    edit_paste_text(e, code, n);
    free(code);
    e->want_col = editor_cursor_col(e);
    editor_set_msg(e, MSG_TTL_MS, tr("Code put in «%s» (Ctrl+Z takes it back)"),
                   doc_base_name(dst));
}

/* ---- the pane where a message or an instruction is written ---------------------- */

/* The text of the pane as a string (buf_get_range gives bytes with no NUL). */
static char *compose_text(const Ai *a, size_t *n)
{
    char *t = doc_all(a->compose, n), *s = xmalloc(*n + 1);

    memcpy(s, t, *n);
    s[*n] = '\0';
    free(t);
    return s;
}

/* Prose more than code: the suggestions would take Enter at the end of a word. */
static Doc *compose_doc(Editor *e, const char *title)
{
    Doc *d = new_doc(e, title, "Markdown");

    d->readonly = 0;
    d->autosuggest = 0;
    return d;
}

/* Opens "[AI] message" under the chat (mode AI_COMPOSE_CHAT) or under the file to change
 * (AI_COMPOSE_CHANGE, info the lines it is about): a Markdown document of its own, so that the
 * text can have many lines, copy and paste; the text left there by Esc is found again. */
static void compose_open(Editor *e, int mode, const char *info)
{
    Ai *a = &e->ai;
    Doc *d;
    Win *host;
    char title[120];

    if (mode == AI_COMPOSE_CHAT)
        snprintf(title, sizeof title, "%s", tr("[AI] message"));
    else
        snprintf(title, sizeof title, tr("[AI] change: %s"), info ? info : "");
    if (e->doc != a->compose)
        a->cfrom = e->doc;
    a->cmode = mode;
    a->hidx = a->nhist;
    if (!a->compose) {
        a->compose = compose_doc(e, title);
        if (a->draft) {
            put(e, a->compose, a->draft, strlen(a->draft), 1);
            free(a->draft);
            a->draft = NULL;
        }
    } else {
        free(a->compose->title);
        a->compose->title = xstrdup(title);
    }
    d = a->compose;
    if ((host = win_of(e, d)) != NULL) {
        editor_focus(e, host);
    } else {
        host = mode == AI_COMPOSE_CHAT && a->chatdoc ? win_of(e, a->chatdoc) : NULL;
        if (host && host != e->layout.active)
            editor_focus(e, host);
        host = e->layout.active;
        /* about six rows of text under the pane; in this pane when there is no room */
        editor_split_at(e, 0, host->h > 16 ? (host->h - 8) * 100 / host->h : 50);
        editor_activate(e, d);
        e->cy = d->buf.nlines - 1;
        e->cx = d->buf.lines[e->cy].len;
    }
    editor_relayout(e);
    editor_set_msg(e, MSG_TTL_MS, "%s", tr("Alt+Enter or Ctrl+Enter sends; "
                                           "Esc closes, and the text stays for the next time"));
}

/* Back where the pane was opened from (or to the chat). The document goes, not to stay among
 * the tabs; with keep its text is the draft that the next pane starts from. */
static void compose_close(Editor *e, int keep)
{
    Ai *a = &e->ai;
    Doc *d = a->compose;

    if (d) {
        size_t n;
        char *t = compose_text(a, &n);

        free(a->draft);
        a->draft = NULL;
        if (keep && n > 0)
            a->draft = t;
        else
            free(t);
        hide(e, d);
        editor_close_doc(e, d);         /* ai_doc_removed forgets it */
    }
    if (a->cfrom && doc_open(e, a->cfrom))
        go_to(e, a->cfrom);
    else if (a->cmode == AI_COMPOSE_CHAT && a->chatdoc)
        go_to(e, a->chatdoc);
}

static void compose_send(Editor *e)
{
    Ai *a = &e->ai;
    size_t n, s = 0, i;
    char *t = compose_text(a, &n);

    while (n > 0 && (t[n - 1] == '\n' || t[n - 1] == ' ' || t[n - 1] == '\t'))
        n--;
    while (s < n && t[s] == '\n')
        s++;
    t[n] = '\0';
    if (s == n) {
        free(t);
        editor_set_msg(e, MSG_TTL_MS, "%s", tr("Write the message first"));
        return;
    }
    hist_add(a, t + s);
    compose_close(e, 0);
    if (a->cmode == AI_COMPOSE_CHAT) {
        send(e, t + s, 0);
    } else {
        char title[160];

        /* the instruction on one line, at the top of the proposal */
        snprintf(title, sizeof title, "%s", t + s);
        for (i = 0; title[i]; i++)
            if (title[i] == '\n' || title[i] == '\t')
                title[i] = ' ';
        change(e, t + s, title, 0);
    }
    free(t);
}

/* Alt+Up and Alt+Down: the messages and instructions given before, then the draft again. */
static void compose_hist(Editor *e, int dir)
{
    Ai *a = &e->ai;
    const char *s;

    if (dir < 0) {
        if (a->hidx == 0 || a->nhist == 0)
            return;
        if (a->hidx >= a->nhist) {
            size_t n;

            free(a->draft);
            a->draft = compose_text(a, &n);
            a->hidx = a->nhist;
        }
        a->hidx--;
    } else {
        if (a->hidx >= a->nhist)
            return;
        a->hidx++;
    }
    s = a->hidx < a->nhist ? a->hist[a->hidx] : a->draft ? a->draft : "";
    put(e, a->compose, s, strlen(s), 1);
    e->cy = e->buf->nlines - 1;
    e->cx = e->buf->lines[e->cy].len;
}

/* ---- the event loop ----------------------------------------------------------- */

int ai_fd(const Editor *e)
{
    return e->ai.on ? e->ai.job.fd : -1;
}

int ai_timeout(const Editor *e)
{
    /* the pipe ended and the process is not collected yet, or the loop watches the command of
     * run.c (one descriptor at a time) */
    if (!e->ai.on)
        return -1;
    return e->ai.job.fd < 0 || (e->run.on && e->run.job.fd >= 0) ? 50 : -1;
}

void ai_pump(Editor *e)
{
    Ai *a = &e->ai;
    char buf[8192];
    int guard = 0, code;

    if (!a->on)
        return;
    while (a->job.fd >= 0 && guard++ < 64) {
        long n = shell_read(&a->job, buf, sizeof buf);
        Doc *d = a->chat ? a->chatdoc : a->prop;

        if (n < 0)
            return;
        if (n == 0)
            break;
        sbuf_add(&a->reply, buf, (size_t)n);
        if (d)
            put(e, d, buf, (size_t)n, 0);
    }
    if (a->job.fd >= 0 && guard >= 64)
        return;
    if (a->job.fd >= 0) {
        close(a->job.fd);
        a->job.fd = -1;
    }
    if (!shell_reap(&a->job))
        return;
    code = shell_exit_code(&a->job);
    shell_close(&a->job);
    a->on = 0;
    drop_tmp(a);
    if (a->chat)
        chat_done(e, code);
    else
        proposal_done(e, code);
}

int ai_key(Editor *e, Key k)
{
    Ai *a = &e->ai;

    /* Ctrl+Enter too, for Windows Terminal, which keeps Alt+Enter for full screen: the console
     * gives it as ^J (code 10), and a click on the hint as Enter with Ctrl */
    if (a->compose && e->doc == a->compose
        && ((k.code == 10 && !k.mods) || (k.code == KEY_ENTER && k.mods == MOD_CTRL))) {
        compose_send(e);
        return 1;
    }
    if (a->compose && e->doc == a->compose && k.mods == MOD_ALT) {
        if (k.code == KEY_ENTER)
            compose_send(e);
        else if (k.code == KEY_UP || k.code == KEY_DOWN)
            compose_hist(e, k.code == KEY_UP ? -1 : 1);
        else
            return 0;
        return 1;
    }
    /* Esc closes the pane, unless it has something else to end first */
    if (a->compose && e->doc == a->compose && k.code == KEY_ESC && !k.mods) {
        if (e->sel_on || e->nxc || e->comp.on || e->snip.on)
            return 0;
        compose_close(e, 1);
        return 1;
    }
    if (k.mods || (k.code != KEY_ENTER && k.code != KEY_ESC))
        return 0;
    if (a->prop && e->doc == a->prop) {
        if (k.code == KEY_ENTER) {
            editor_ai_apply(e);
        } else {
            a->stopped = a->on;
            discard(e);
            editor_set_msg(e, MSG_TTL_MS, "%s", tr("Proposal discarded"));
        }
        return 1;
    }
    if (a->chatdoc && e->doc == a->chatdoc) {
        if (k.code == KEY_ENTER) {
            chat_enter(e);
        } else if (a->on && a->chat) {
            editor_cmd_ai_stop(e);
        } else {
            return 0;
        }
        return 1;
    }
    return 0;
}

void ai_doc_removed(Editor *e, Doc *d)
{
    Ai *a = &e->ai;

    if (d == a->prop) {
        if (a->on && !a->chat)
            kill_job(e);
        a->prop = NULL;
        free(a->old);
        free(a->neu);
        a->old = a->neu = NULL;
    }
    if (d == a->chatdoc) {
        if (a->on && a->chat)
            kill_job(e);
        a->chatdoc = NULL;
        a->conv.len = 0;
    }
    if (d == a->compose)
        a->compose = NULL;
    if (d == a->cfrom)
        a->cfrom = NULL;
    if (d == a->src)
        a->src = NULL;
    if (d == a->ctx)
        a->ctx = NULL;
}

/* At exit, before the session is written: the chat pane stays, so that the session keeps it;
 * a proposal does not outlive the text it was made for. */
void ai_shutdown(Editor *e)
{
    kill_job(e);
    if (e->ai.prop)
        hide(e, e->ai.prop);
    if (e->ai.compose)
        compose_close(e, 1);            /* its text goes in the session as the draft */
}

void editor_ai_restore(Editor *e, Doc *ctx, const char *conv, size_t convlen, const char *text,
                       size_t textlen, const char *draft, size_t draftlen)
{
    Ai *a = &e->ai;

    put(e, chat_doc(e), text, textlen, 1);
    free(a->draft);
    a->draft = NULL;
    if (draftlen > 0) {
        a->draft = xmalloc(draftlen + 1);
        memcpy(a->draft, draft, draftlen);
        a->draft[draftlen] = '\0';
    }
    a->conv.len = 0;
    sbuf_add(&a->conv, conv, convlen);
    a->ctx = ctx;
}

void ai_free(Editor *e)
{
    Ai *a = &e->ai;
    size_t i;

    kill_job(e);
    sbuf_free(&a->reply);
    sbuf_free(&a->conv);
    for (i = 0; i < a->nhist; i++)
        free(a->hist[i]);
    free(a->hist);
    free(a->old);
    free(a->neu);
    free(a->draft);
    memset(a, 0, sizeof *a);
}

/* ---- commands ----------------------------------------------------------------- */

void editor_cmd_ai_ask(Editor *e)
{
    char info[64];
    size_t y0, x0, y1, x1;

    if (is_ai_doc(e, e->doc) || e->doc->scratch || e->doc->readonly) {
        change(e, "", "", 0);           /* says why not */
        return;
    }
    if (!have_cmd(e))
        return;
    part_range(e, 0, &y0, &x0, &y1, &x1);
    y1 = part_last(y0, y1, x1);
    if (y0 == y1)
        snprintf(info, sizeof info, tr("line %zu"), y0 + 1);
    else
        snprintf(info, sizeof info, tr("lines %zu-%zu"), y0 + 1, y1 + 1);
    compose_open(e, AI_COMPOSE_CHANGE, info);
}

void editor_cmd_ai_chat(Editor *e)
{
    Ai *a = &e->ai;

    if (a->chatdoc && e->doc == a->chatdoc) {
        hide(e, a->chatdoc);
        if (a->ctx && doc_open(e, a->ctx))
            go_to(e, a->ctx);
        return;
    }
    if (!have_cmd(e))
        return;
    if (!is_ai_doc(e, e->doc) && e->doc != e->run.out)
        a->ctx = e->doc;
    show(e, chat_doc(e), 0, chat_side(e));
    compose_open(e, AI_COMPOSE_CHAT, NULL);
}

void editor_cmd_ai_explain(Editor *e)
{
    if (is_ai_doc(e, e->doc) || e->doc->scratch) {
        editor_set_msg(e, MSG_TTL_MS, "%s", tr("The AI works on the text of a file: go to one"));
        return;
    }
    send(e, tr("Explain this code."), 1);
}

void editor_cmd_ai_document(Editor *e)
{
    change(e, "Add documentation comments in the usual style of the language (docstrings, "
              "Javadoc, PHPDoc, Doxygen...) to the definitions in the PART. Do not change the "
              "code.", tr("Document with the AI"), 0);
}

void editor_cmd_ai_fix(Editor *e)
{
    const Run *r = &e->run;
    const Buffer *b;
    SBuf instr = SBUF_INIT;
    size_t y, k;

    if (!r->out || r->err_line == 0 || r->err_line > r->out->buf.nlines) {
        editor_set_msg(e, MSG_TTL_MS, "%s", tr("No error to fix: go to one with F8 first"));
        return;
    }
    b = &r->out->buf;
    sbuf_adds(&instr, "Fix this error that a tool reported for the file:\n");
    for (y = r->err_line - 1, k = 0; y < b->nlines && k < 6; y++, k++) {
        sbuf_add(&instr, b->lines[y].s ? b->lines[y].s : "", b->lines[y].len);
        sbuf_add(&instr, "\n", 1);
    }
    sbuf_add(&instr, "", 1);
    change(e, instr.p, tr("Fix the error with the AI"), AI_FIX_AROUND);
    sbuf_free(&instr);
}

void editor_cmd_ai_new_chat(Editor *e)
{
    e->ai.conv.len = 0;
    if (e->ai.chatdoc)
        put(e, e->ai.chatdoc, "", 0, 1);
    editor_set_msg(e, MSG_TTL_MS, "%s", tr("New AI chat"));
}

void editor_cmd_ai_stop(Editor *e)
{
    if (!e->ai.on) {
        editor_set_msg(e, MSG_TTL_MS, "%s", tr("The AI is not answering"));
        return;
    }
    e->ai.stopped = 1;
    shell_stop(&e->ai.job);
    editor_set_msg(e, MSG_TTL_MS, "%s", tr("Stop requested"));
}

/* ---- models ------------------------------------------------------------------- */

/* "ai =" is a command of its own (no model of [ai] has its name): shown first in the list. */
static int raw_cmd(const Editor *e)
{
    return e->cfg.ai[0] && config_ai_model(&e->cfg) < 0;
}

static void models_open(Editor *e, long sel)
{
    const Config *c = &e->cfg;
    long cur = config_ai_model(c);
    size_t i, raw = (size_t)raw_cmd(e);
    const char *on = e->glyphs == GLYPHS_ASCII ? "* " : "\xe2\x97\x8f ";

    picker_open(&e->picker, tr("AI model"));
    e->picker_kind = PK_AIMODELS;
    e->pal_w1 = 0;
    for (i = 0; i < raw + c->nai; i++) {
        const char *name = raw && i == 0 ? tr("(ai =)") : c->ai_models[i - raw].name;
        const char *cmd = raw && i == 0 ? c->ai : c->ai_models[i - raw].cmd;
        int in_use = raw ? i == 0 : (long)i == cur;
        SBuf b = SBUF_INIT;
        int w;

        sbuf_adds(&b, in_use ? on : "  ");
        sbuf_adds(&b, name);
        w = (int)utf8_cols(b.p, b.len, b.len, 0);
        e->pal_w1 = w > e->pal_w1 ? w : e->pal_w1;
        sbuf_adds(&b, "\x1f");
        sbuf_adds(&b, cmd);
        sbuf_add(&b, "", 1);
        picker_add(&e->picker, b.p);
        sbuf_free(&b);
    }
    picker_filter(&e->picker);
    if (e->picker.nitems == 0)
        editor_set_msg(e, MSG_TTL_MS, "%s", tr("No AI model yet: Ins adds one"));
    if (sel < 0)
        sel = raw ? 0 : cur;
    if (sel >= 0 && (size_t)sel < e->picker.nitems)
        picker_select_item(&e->picker, (size_t)sel);
}

void editor_cmd_ai_model(Editor *e)
{
    if (!e->cfgdir) {
        editor_set_err(e, MSG_TTL_MS, "%s", tr("No configuration folder (HOME is not set)"));
        return;
    }
    models_open(e, -1);
}

static int drop_all(const char *key, void *ctx)
{
    (void)key;
    (void)ctx;
    return 1;
}

/* Writes "ai =" and the [ai] section of the user's configuration as e->cfg has them. */
static int models_save(Editor *e)
{
    const Config *c = &e->cfg;
    CfgPair top, *p = xmalloc((c->nai + 1) * sizeof *p);
    char file[4096], err[300];
    size_t i;
    int r;

    for (i = 0; i < c->nai; i++) {
        p[i].key = c->ai_models[i].name;
        p[i].value = c->ai_models[i].cmd;
    }
    snprintf(file, sizeof file, "%s/config", e->cfgdir);
    r = cfgsave_replace(file, "ai", drop_all, NULL, p, c->nai, err, sizeof err);
    top.key = "ai";
    top.value = c->ai;
    if (r == 0)
        r = cfgsave_write(file, NULL, &top, 1, err, sizeof err);
    if (r < 0)
        editor_set_err(e, MSG_TTL_MS, "%s", err);
    free(p);
    return r;
}

static long model_find(const Editor *e, const char *name)
{
    size_t i;

    for (i = 0; i < e->cfg.nai; i++)
        if (strcmp(e->cfg.ai_models[i].name, name) == 0)
            return (long)i;
    return -1;
}

/* The command written in "ai =" becomes a model, so that choosing another one keeps it. */
static void raw_to_model(Editor *e)
{
    char name[32];
    int k;

    if (!raw_cmd(e))
        return;
    snprintf(name, sizeof name, "default");
    for (k = 2; model_find(e, name) >= 0; k++)
        snprintf(name, sizeof name, "default%d", k);
    config_ai_set(&e->cfg, name, e->cfg.ai);
    snprintf(e->cfg.ai, sizeof e->cfg.ai, "%s", name);
}

/* A name can be a key of the configuration: no "=", no "#", not a section. */
static int name_ok(const char *s)
{
    return *s && *s != '[' && !strchr(s, '=') && !strchr(s, '#') &&
           strlen(s) < sizeof ((Config *)0)->ai;
}

/* The command of a model: asked (init: the one it has); 0 when not given. */
static size_t ask_cmd(Editor *e, const char *name, const char *init, char *out, size_t cap)
{
    char label[200];
    size_t n;

    snprintf(label, sizeof label, tr("Command of «%s»: "), name);
    for (;;) {
        n = editor_prompt(e, label, init, out, cap);
        if (n == 0 || !strchr(out, '#'))
            return n;
        editor_set_err(e, MSG_TTL_MS, "%s", tr("A command cannot hold «#» (it starts a comment)"));
        init = out;
    }
}

static void model_add(Editor *e)
{
    char name[64], cmd[512];

    for (;;) {
        if (editor_prompt(e, tr("Name of the new model: "), "", name, sizeof name) == 0)
            return;
        if (!name_ok(name)) {
            editor_set_err(e, MSG_TTL_MS, "%s", tr("Invalid name: no «=», «#» or «[»"));
            continue;
        }
        if (model_find(e, name) < 0)
            break;
        editor_set_err(e, MSG_TTL_MS, tr("The model «%s» exists already"), name);
    }
    if (ask_cmd(e, name, "", cmd, sizeof cmd) == 0)
        return;
    config_ai_set(&e->cfg, name, cmd);
    if (!e->cfg.ai[0])
        snprintf(e->cfg.ai, sizeof e->cfg.ai, "%s", name);
    if (models_save(e) == 0)
        editor_set_msg(e, MSG_TTL_MS, tr("Model «%s» added"), name);
    models_open(e, model_find(e, name) + raw_cmd(e));
}

int editor_ai_models_key(Editor *e, Key k)
{
    Config *c = &e->cfg;
    long idx, m;
    char name[512], cmd[512];

    if (e->picker_kind != PK_AIMODELS || k.mods & MOD_ALT ||
        (k.code != KEY_ENTER && k.code != KEY_INS && k.code != KEY_DEL && k.code != CTRL('e')))
        return 0;
    if (k.code == KEY_INS) {
        picker_close(&e->picker);
        model_add(e);
        if (!e->picker.on)
            models_open(e, -1);
        return 1;
    }
    idx = picker_chosen(&e->picker);
    if (idx < 0)
        return 1;
    m = idx - raw_cmd(e);
    /* the first item may be the command written in "ai =" (m -1), with no name */
    snprintf(name, sizeof name, "%s", m < 0 ? "ai" : c->ai_models[m].name);
    picker_close(&e->picker);
    if (k.code == KEY_ENTER) {
        if (m >= 0) {
            raw_to_model(e);            /* else the command of "ai =" would be lost */
            snprintf(c->ai, sizeof c->ai, "%s", name);
            if (models_save(e) < 0)
                return 1;
        }
        editor_set_msg(e, MSG_TTL_MS, tr("AI model: %s"), m < 0 ? c->ai : name);
        return 1;
    }
    if (k.code == CTRL('e')) {
        if (ask_cmd(e, name, m < 0 ? c->ai : c->ai_models[m].cmd, cmd, sizeof cmd) > 0) {
            if (m < 0)
                snprintf(c->ai, sizeof c->ai, "%s", cmd);
            else
                config_ai_set(c, name, cmd);
            if (models_save(e) == 0)
                editor_set_msg(e, MSG_TTL_MS, tr("Model «%s» changed"), name);
        }
        models_open(e, idx);
        return 1;
    }
    if (editor_ask(e, tr("Remove the model? (y/n)"), "sn") != 's') {
        models_open(e, idx);
        return 1;
    }
    if (m >= 0) {
        int in_use = config_ai_model(c) == m;

        config_ai_set(c, name, NULL);
        if (in_use)
            snprintf(c->ai, sizeof c->ai, "%s", c->nai > 0 ? c->ai_models[0].name : "");
    } else {
        snprintf(c->ai, sizeof c->ai, "%s", c->nai > 0 ? c->ai_models[0].name : "");
    }
    if (models_save(e) == 0)
        editor_set_msg(e, MSG_TTL_MS, tr("Model «%s» removed"), name);
    if (c->nai > 0)
        models_open(e, idx > 0 ? idx - 1 : 0);
    return 1;
}
