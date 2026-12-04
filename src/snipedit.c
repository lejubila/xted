/* The commands of the snippets: insert one from a list, edit the files, make one from the
 * selection, copy a built-in one into the user's file. */
#include "sys.h"
#include "edit.h"
#include "editor.h"
#include "i18n.h"
#include "langs.h"
#include "picker.h"
#include "snippet.h"
#include "syntax.h"
#include "utf8.h"
#include "util.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

static const char *doc_lang(const Editor *e)
{
    return e->doc->syn ? syn_name(e->doc->syn) : NULL;
}

/* A .snippets file is open: its language from its name (C.snippets, "" for all.snippets). */
static int in_file(const Editor *e, char *lang, size_t n)
{
    const char *p = e->doc->buf.path, *base;
    size_t l = p ? strlen(p) : 0;

    if (l < 9 || strcmp(p + l - 9, ".snippets") != 0)
        return 0;
    base = strrchr(p, '/');
    base = base ? base + 1 : p;
    snprintf(lang, n, "%.*s", (int)(p + l - 9 - base), base);
    if (strcmp(lang, "all") == 0)
        lang[0] = '\0';
    return 1;
}

/* The language the snippets are for: the document's, or the one of the .snippets file open. */
static void target_lang(const Editor *e, char *lang, size_t n)
{
    if (!in_file(e, lang, n))
        snip_file_lang(doc_lang(e), lang, n);
}

static const char *src_name(int src)
{
    return src == SNIP_PROJECT ? tr("project") : src == SNIP_USER ? tr("user") : tr("built-in");
}

/* The first line of a body, for a list. */
static void first_line(SBuf *o, const char *body)
{
    const char *nl;

    while (*body == '\t' || *body == ' ')
        body++;
    nl = strchr(body, '\n');
    sbuf_add(o, body, nl ? (size_t)(nl - body) : strlen(body));
}

static void list_name(Editor *e, SBuf *b, const char *name)
{
    int w;

    sbuf_adds(b, name);
    w = (int)utf8_cols(b->p, b->len, b->len, 0);
    e->pal_w1 = w > e->pal_w1 ? w : e->pal_w1;
    sbuf_adds(b, "\x1f");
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

/* ---- insert ---- */

void editor_cmd_snippet_insert(Editor *e)
{
    size_t n, i, k;
    const Snip *v = snip_for(doc_lang(e), e->doc->buf.path, &n);

    if (n == 0) {
        editor_set_msg(e, MSG_TTL_MS, "%s", tr("No snippets for this language"));
        return;
    }
    picker_open(&e->picker, tr("Insert snippet"));
    e->picker_kind = PK_SNIPPETS;
    e->pal_w1 = 0;
    /* the user's and the project's first: they are the ones looked for */
    for (k = 0; k < 2 * n; k++) {
        SBuf b = SBUF_INIT;

        i = k % n;
        if ((k < n) == (v[i].src == SNIP_BUILTIN))
            continue;
        list_name(e, &b, v[i].name);
        if (v[i].desc)
            sbuf_adds(&b, v[i].desc);
        else
            first_line(&b, v[i].body);
        if (v[i].src != SNIP_BUILTIN)
            sbuf_addf(&b, "  (%s)", src_name(v[i].src));
        sbuf_add(&b, "", 1);
        picker_add(&e->picker, b.p);
        sbuf_free(&b);
    }
    picker_filter(&e->picker);
}

static void insert_chosen(Editor *e, const char *item)
{
    const char *sep = strchr(item, '\x1f');
    size_t n, i, nn = sep ? (size_t)(sep - item) : strlen(item);
    const Snip *v = snip_for(doc_lang(e), e->doc->buf.path, &n);
    char *sel = NULL;

    if (e->doc->readonly) {
        editor_set_err(e, MSG_TTL_MS, "%s",
                       tr("File is read-only (Alt+S to save under another name)"));
        return;
    }
    for (i = 0; i < n; i++)
        if (strlen(v[i].name) == nn && memcmp(v[i].name, item, nn) == 0)
            break;
    if (i == n)
        return;
    buf_undo_close(e->buf);
    buf_undo_begin(e->buf, e->cy, e->cx);
    e->undo_hold++;
    if (edit_sel_active(e)) {
        /* the selection goes, and is what $TM_SELECTED_TEXT gives */
        size_t y0, x0, y1, x1, len;
        char *t;

        edit_sel_range(e, &y0, &x0, &y1, &x1);
        t = buf_get_range(e->buf, y0, x0, y1, x1, &len);
        sel = xmalloc(len + 1);
        memcpy(sel, t, len);
        sel[len] = '\0';
        free(t);
        buf_delete_range(e->buf, y0, x0, y1, x1);
        e->cy = y0;
        e->cx = x0;
        e->sel_on = 0;
    }
    edit_expand_snippet(e, e->cx, v[i].body, v[i].vsc, sel);
    e->undo_hold--;
    buf_undo_cursor(e->buf, e->cy, e->cx);
    buf_undo_close(e->buf);
    e->want_col = editor_cursor_col(e);
    free(sel);
}

/* ---- the files ---- */

static int make_dir(const char *path)
{
    char *dir = xstrdup(path), *slash = strrchr(dir, '/');
    int r = 0;

    if (slash && slash != dir) {
        *slash = '\0';
        if (sys_mkdir(dir, 0755) < 0 && errno != EEXIST)
            r = -1;
    }
    free(dir);
    return r;
}

static void add_line(SBuf *b, const char *s)
{
    sbuf_adds(b, s);
    sbuf_adds(b, "\n");
}

/* Opens the .snippets file of lang ("" for all.snippets) for the user or the project; a new one
 * starts with how it is written. Returns the document, now the active one, or NULL. */
static Doc *open_file(Editor *e, int src, const char *lang, const char *docpath)
{
    char *path = snip_file_path(src, lang && lang[0] ? lang : NULL, docpath), err[256];
    Doc *d;

    if (!path) {
        editor_set_err(e, MSG_TTL_MS, "%s", tr("No folder for the snippets"));
        return NULL;
    }
    if (make_dir(path) < 0) {
        editor_set_err(e, MSG_TTL_MS, tr("Cannot create the folder of %s"), path);
        free(path);
        return NULL;
    }
    buf_undo_close(e->buf);
    d = editor_open_doc(e, path, err, sizeof err);
    if (!d) {
        editor_set_err(e, MSG_TTL_MS, "%s: %s", path, err);
        free(path);
        return NULL;
    }
    free(path);
    if (d->buf.is_new && d->buf.nlines == 1 && d->buf.lines[0].len == 0) {
        SBuf t = SBUF_INIT;
        size_t y = 0, x = 0, nv, k;
        const SnipVarDef *vd;

        add_line(&t, tr("# Snippets for xted. Each one is written as:"));
        add_line(&t, "#");
        add_line(&t, tr("#   # what it does (shown in the lists)"));
        add_line(&t, tr("#   snippet name"));
        add_line(&t,
                 tr("#   the text: $1, ${2:default} are the fields Tab visits, $0 where it ends,"));
        add_line(&t, tr("#   the same field again repeats what is typed, $$ is a dollar,"));
        add_line(&t, tr("#   a tab is a level of indentation"));
        add_line(&t, tr("#   endsnippet"));
        add_line(&t, "#");
        add_line(&t, tr("# ${1|a,b,c|} is a field with a choice: its items are offered in a list."));
        add_line(&t, tr("# \"disable name\" hides a built-in snippet. Once saved they are ready."));
        add_line(&t, "#");
        add_line(&t, tr("# Variables (also as ${NAME} or ${NAME:default}):"));
        vd = snip_vars(&nv);
        for (k = 0; k < nv; k++) {
            char row[160];

            snprintf(row, sizeof row, "#   $%-22s %s", vd[k].name, tr(vd[k].what));
            add_line(&t, row);
        }
        buf_undo_begin(e->buf, 0, 0);
        buf_insert_text(e->buf, &y, &x, t.p, t.len);
        buf_undo_close(e->buf);
        e->cy = y;
        e->cx = x;
        sbuf_free(&t);
    }
    return d;
}

/* Adds a snippet at the end of the active document (a .snippets file); the cursor goes to the
 * first line of its body. */
static void append_snippet(Editor *e, const char *name, const char *body)
{
    SBuf t = SBUF_INIT;
    Buffer *b = e->buf;
    size_t y = b->nlines - 1, x = b->lines[y].len, by;

    if (x > 0)
        sbuf_adds(&t, "\n");
    if (y > 0 || x > 0)
        sbuf_adds(&t, "\n");
    sbuf_addf(&t, "snippet %s\n", name);
    by = y + (x > 0) + (y > 0 || x > 0) + 1;
    sbuf_adds(&t, body);
    sbuf_adds(&t, "\nendsnippet\n");
    buf_undo_begin(b, e->cy, e->cx);
    buf_insert_text(b, &y, &x, t.p, t.len);
    buf_undo_cursor(b, by, 0);
    buf_undo_close(b);
    sbuf_free(&t);
    e->cy = by < b->nlines ? by : b->nlines - 1;
    e->cx = 0;
    e->sel_on = 0;
    e->want_col = 0;
}

static int name_ok(const char *s)
{
    if (!*s)
        return 0;
    for (; *s; s++)
        if (*s == ' ' || *s == '\t')
            return 0;
    return 1;
}

/* ---- edit ---- */

void editor_cmd_snippet_edit(Editor *e)
{
    char fl[64];
    size_t i;

    picker_open(&e->picker, tr("Edit snippets of"));
    e->picker_kind = PK_SNIPLANGS;
    target_lang(e, fl, sizeof fl);
    if (fl[0])
        picker_add(&e->picker, fl);
    picker_add(&e->picker, tr("All languages"));
    for (i = 0; i < lang_ndefs; i++) {
        const char *nm = lang_defs[i].name;

        if (strchr(nm, '/') || strcmp(nm, fl) == 0 || strcmp(nm, "Snippets") == 0)
            continue;
        picker_add(&e->picker, nm);
    }
    picker_filter(&e->picker);
}

static void lang_chosen(Editor *e, const char *item)
{
    char *u, *p;

    snprintf(e->sn_lang, sizeof e->sn_lang, "%s",
             strcmp(item, tr("All languages")) == 0 ? "" : item);
    p = e->doc->buf.path ? snip_file_path(SNIP_PROJECT, e->sn_lang, e->doc->buf.path) : NULL;
    if (!p) {
        open_file(e, SNIP_USER, e->sn_lang, NULL);
        return;
    }
    u = snip_file_path(SNIP_USER, e->sn_lang, NULL);
    free(e->sn_proj);
    e->sn_proj = xstrdup(e->doc->buf.path);
    picker_open(&e->picker, tr("Snippets of"));
    e->picker_kind = PK_SNIPDEST;
    e->pal_w1 = 0;
    {
        SBuf b = SBUF_INIT;
        char shown[512];

        list_name(e, &b, tr("user"));
        home_short(u ? u : "", shown, sizeof shown);
        sbuf_adds(&b, shown);
        sbuf_add(&b, "", 1);
        picker_add(&e->picker, b.p);
        b.len = 0;
        list_name(e, &b, tr("project"));
        home_short(p, shown, sizeof shown);
        sbuf_adds(&b, shown);
        sbuf_add(&b, "", 1);
        picker_add(&e->picker, b.p);
        sbuf_free(&b);
    }
    picker_filter(&e->picker);
    free(u);
    free(p);
}

/* ---- from the selection ---- */

static size_t blank_len(const char *s, size_t n)
{
    size_t i = 0;

    while (i < n && (s[i] == ' ' || s[i] == '\t'))
        i++;
    return i;
}

/* The selected text as a body: the indentation common to its lines goes, a level of the
 * document's becomes a tab, a dollar is written $$. */
static void sel_body(const Editor *e, SBuf *o)
{
    size_t y0, x0, y1, x1, y, min = (size_t)-1, unit = 0;
    const Buffer *b = e->buf;

    edit_sel_range((Editor *)e, &y0, &x0, &y1, &x1);
    if (y1 > y0 && x1 == 0)
        y1--, x1 = b->lines[y1].len;            /* a selection of whole lines */
    if (x0 <= blank_len(b->lines[y0].s, b->lines[y0].len))
        x0 = 0;                                 /* from the start of the text: its indentation */
    if (e->doc->expand_tab && e->doc->indent_w > 0)
        unit = (size_t)e->doc->indent_w;
    for (y = y0; y <= y1; y++) {
        const Line *l = &b->lines[y];
        size_t from = y == y0 ? x0 : 0, bl;

        if (y == y0 && from > 0)
            continue;
        bl = blank_len(l->s, l->len);
        if (bl < l->len && bl < min)
            min = bl;
    }
    if (min == (size_t)-1)
        min = 0;
    for (y = y0; y <= y1; y++) {
        const Line *l = &b->lines[y];
        size_t from = y == y0 ? x0 : 0, to = y == y1 ? x1 : l->len, i, bl;

        if (from == 0)
            from = min < to ? min : to;
        if (y == y0 && x0 > 0)
            from = x0 + blank_len(l->s + x0, to - x0);
        if (y > y0)
            sbuf_add(o, "\n", 1);
        /* the rest of the indentation as tabs, a level each */
        bl = from + blank_len(l->s + from, to - from);
        for (i = from; i < bl;) {
            size_t k = i;

            while (k < bl && l->s[k] == ' ')
                k++;
            if (l->s[i] == '\t') {
                sbuf_add(o, "\t", 1);
                i++;
            } else if (unit && k - i >= unit) {
                sbuf_add(o, "\t", 1);
                i += unit;
            } else {
                sbuf_add(o, l->s + i, 1);
                i++;
            }
        }
        for (i = bl; i < to; i++) {
            if (l->s[i] == '$')
                sbuf_add(o, "$", 1);
            sbuf_add(o, l->s + i, 1);
        }
    }
}

void editor_cmd_snippet_from_selection(Editor *e)
{
    char name[64], fl[64];
    SBuf body = SBUF_INIT;

    if (!edit_sel_active(e)) {
        editor_set_msg(e, MSG_TTL_MS, "%s", tr("Select the text of the snippet first"));
        return;
    }
    sel_body(e, &body);
    sbuf_add(&body, "", 1);
    target_lang(e, fl, sizeof fl);
    for (;;) {
        if (editor_prompt(e, tr("Snippet name: "), "", name, sizeof name) == 0) {
            sbuf_free(&body);
            return;
        }
        if (name_ok(name))
            break;
        editor_set_err(e, MSG_TTL_MS, "%s", tr("A snippet name has no blanks"));
    }
    if (open_file(e, SNIP_USER, fl, NULL)) {
        append_snippet(e, name, body.p);
        editor_set_msg(e, MSG_TTL_MS, "%s",
                       tr("Snippet added: put the fields ($1, ${2:text}) and save"));
    }
    sbuf_free(&body);
}

/* ---- copy a built-in one ---- */

void editor_cmd_snippet_copy(Editor *e)
{
    size_t n, i;
    const SnipDef *v;

    target_lang(e, e->sn_lang, sizeof e->sn_lang);
    v = snip_lang(e->sn_lang[0] ? e->sn_lang : NULL, &n);

    if (n == 0) {
        editor_set_msg(e, MSG_TTL_MS, "%s", tr("No built-in snippets for this language"));
        return;
    }
    picker_open(&e->picker, tr("Copy a built-in snippet"));
    e->picker_kind = PK_SNIPCOPY;
    e->pal_w1 = 0;
    for (i = 0; i < n; i++) {
        SBuf b = SBUF_INIT;

        list_name(e, &b, v[i].name);
        first_line(&b, v[i].body);
        sbuf_add(&b, "", 1);
        picker_add(&e->picker, b.p);
        sbuf_free(&b);
    }
    picker_filter(&e->picker);
}

static void copy_chosen(Editor *e, size_t idx)
{
    size_t n;
    const SnipDef *v = snip_lang(e->sn_lang, &n);
    char *name, *body, lang[64];

    if (idx >= n)
        return;
    name = xstrdup(v[idx].name);
    body = xstrdup(v[idx].body);
    /* into the .snippets file open, else into the user's one */
    if (in_file(e, lang, sizeof lang) && e->doc->readonly) {
        editor_set_err(e, MSG_TTL_MS, "%s",
                       tr("File is read-only (Alt+S to save under another name)"));
    } else if (in_file(e, lang, sizeof lang) || open_file(e, SNIP_USER, e->sn_lang, NULL)) {
        append_snippet(e, name, body);
        editor_set_msg(e, MSG_TTL_MS, "%s",
                       tr("Copied: once saved it takes the place of the built-in one"));
    }
    free(name);
    free(body);
}

/* ---- from the lists ---- */

void editor_snip_pick(Editor *e, int kind, size_t idx)
{
    const char *item = idx < e->picker.nitems ? e->picker.items[idx] : NULL;

    if (!item)
        return;
    if (kind == PK_SNIPPETS) {
        insert_chosen(e, item);
    } else if (kind == PK_SNIPLANGS) {
        lang_chosen(e, item);
    } else if (kind == PK_SNIPDEST) {
        open_file(e, idx == 0 ? SNIP_USER : SNIP_PROJECT, e->sn_lang, e->sn_proj);
    } else if (kind == PK_SNIPCOPY) {
        copy_chosen(e, idx);
    }
}

void editor_snip_saved(Editor *e, const Doc *d)
{
    const Buffer *b = &d->buf;
    size_t n = b->path ? strlen(b->path) : 0, tn, line;
    const char *msg;
    char *t;

    if (n < 9 || strcmp(b->path + n - 9, ".snippets") != 0)
        return;
    t = buf_get_range(b, 0, 0, b->nlines - 1, b->lines[b->nlines - 1].len, &tn);
    if (snip_check(t, tn, &line, &msg) < 0) {
        editor_set_err(e, MSG_TTL_MS, tr("Snippets: line %zu: %s"), line + 1, tr(msg));
        if (d == e->doc && line < b->nlines) {
            e->cy = line;
            e->cx = 0;
            e->sel_on = 0;
            e->want_col = 0;
        }
    }
    free(t);
}
