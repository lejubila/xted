/* Keyboard macros: recording the keys (next_key hands them over), playing them back (next_key
 * takes them from the macro), again and again or on each line of the selection, as one undo
 * step; the macros kept with a name in <config>/macros/. */
#include "commands.h"
#include "edit.h"
#include "editor.h"
#include "i18n.h"
#include "macro.h"
#include "picker.h"
#include "sys.h"
#include "util.h"

#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MACRO_REPEAT_MAX 100000

int editor_macro_next(Editor *e, Key *k)
{
    const MacroStep *s;

    if (!e->mplay || e->mpi >= e->mplay->n)
        return 0;
    s = &e->mplay->v[e->mpi++];
    *k = s->key;
    if (k->code == KEY_PASTE)
        term_paste_set(s->text ? s->text : "", s->text ? strlen(s->text) : 0);
    return 1;
}

void editor_macro_note(Editor *e, Key k)
{
    if (!e->mrec_on || k.code == KEY_NONE || k.code == KEY_FOCUS_IN || k.code == KEY_FOCUS_OUT ||
        k.code == KEY_EOF)
        return;
    if (k.code == KEY_MOUSE) {
        MouseEv ev = term_mouse_event();

        if (ev.kind == MOUSE_PRESS)
            editor_set_msg(e, MSG_TTL_MS, "%s", tr("The mouse is not recorded in a macro"));
        return;
    }
    if (k.code == KEY_PASTE) {
        size_t n;
        const char *t = term_paste_text(&n);

        macro_add(&e->mrec, k, t, n);
        return;
    }
    macro_add(&e->mrec, k, NULL, 0);
}

void editor_macro_mark(Editor *e)
{
    /* a key with nothing open: the command it runs (or the list it opens) starts here */
    if (e->mrec_on && !e->picker.on && e->menu.open < 0 && e->find.mode == FIND_OFF &&
        e->mrec.n > 0)
        e->mmark = e->mrec.n - 1;
}

void editor_cmd_macro_record(Editor *e)
{
    if (e->mplay) {
        editor_set_msg(e, MSG_TTL_MS, "%s", tr("A macro cannot record a macro"));
        return;
    }
    if (!e->mrec_on) {
        macro_cut(&e->mrec, 0);
        e->mmark = 0;
        e->mrec_on = 1;
        editor_set_msg(e, MSG_TTL_MS, "%s", tr("Recording a macro: F9 stops"));
        return;
    }
    /* the keys that stopped it are not part of it */
    macro_cut(&e->mrec, e->mmark);
    e->mrec_on = 0;
    if (e->mrec.n == 0) {
        editor_set_msg(e, MSG_TTL_MS, "%s", tr("Empty macro: the last one is kept"));
        return;
    }
    macro_copy(&e->mlast, &e->mrec);
    macro_cut(&e->mrec, 0);
    editor_set_msg(e, MSG_TTL_MS, tr("Macro recorded: %zu keys (Shift+F9 plays it)"),
                   e->mlast.n);
}

/* The undo groups of each document before a run, to make one of all those it adds. */
typedef struct {
    Doc *doc;
    size_t cur;
} UndoMark;

static UndoMark *marks_take(Editor *e, size_t *n)
{
    UndoMark *m = xmalloc((e->ndocs + 1) * sizeof *m);
    size_t i;

    for (i = 0; i < e->ndocs; i++) {
        buf_undo_close(&e->docs[i]->buf);
        m[i].doc = e->docs[i];
        m[i].cur = e->docs[i]->buf.undo.cur;
    }
    *n = e->ndocs;
    return m;
}

static void marks_merge(Editor *e, UndoMark *m, size_t n)
{
    size_t i, k;

    for (i = 0; i < e->ndocs; i++)
        for (k = 0; k < n; k++)
            if (m[k].doc == e->docs[i] && !e->docs[i]->hex && !e->docs[i]->img) {
                undo_merge(&e->docs[i]->buf.undo, m[k].cur);
                e->docs[i]->buf.modified =
                    e->docs[i]->buf.undo.cur != e->docs[i]->buf.undo.saved_at;
            }
    free(m);
}

/* Plays the last macro once. */
static void play_once(Editor *e)
{
    e->mplay = &e->mlast;
    e->mpi = 0;
    while (e->mplay && e->mpi < e->mplay->n && !e->quit) {
        Key k;

        if (editor_next_key(e, &k) < 0)
            break;
        editor_key(e, k);
    }
    e->mplay = NULL;
}

/* Can the last macro be played? Says why not. */
static int can_play(Editor *e)
{
    if (e->mrec_on) {
        macro_cut(&e->mrec, e->mmark);
        editor_set_msg(e, MSG_TTL_MS, "%s", tr("Recording: stop it first (F9)"));
        return 0;
    }
    if (e->mplay) {
        editor_set_msg(e, MSG_TTL_MS, "%s", tr("A macro cannot play a macro"));
        return 0;
    }
    if (e->mlast.n == 0) {
        editor_set_msg(e, MSG_TTL_MS, "%s", tr("No macro: F9 records one"));
        return 0;
    }
    return 1;
}

size_t editor_macro_play_times(Editor *e, size_t times)
{
    size_t n, runs = 0;
    UndoMark *m = marks_take(e, &n);

    while ((times == 0 || runs < times) && runs < MACRO_REPEAT_MAX && !e->quit) {
        const Doc *d = e->doc;
        size_t y = e->cy;

        play_once(e);
        runs++;
        /* to the end: as long as it takes the cursor to a later line */
        if (times == 0 && (e->doc != d || e->cy <= y))
            break;
    }
    marks_merge(e, m, n);
    return runs;
}

void editor_cmd_macro_play(Editor *e)
{
    if (can_play(e))
        editor_macro_play_times(e, 1);
}

void editor_cmd_macro_repeat(Editor *e)
{
    char ans[32], *end;
    long times;
    size_t runs;

    if (!can_play(e))
        return;
    if (!editor_prompt(e, tr("Play the macro how many times (0: to the end)? "), "", ans,
                       sizeof ans))
        return;
    times = strtol(ans, &end, 10);
    if (times < 0 || end == ans || *end) {
        editor_set_err(e, MSG_TTL_MS, "%s", tr("Not a number of times"));
        return;
    }
    runs = editor_macro_play_times(e, (size_t)times);
    editor_set_msg(e, MSG_TTL_MS, tr("Macro played %zu times"), runs);
}

void editor_cmd_macro_lines(Editor *e)
{
    size_t y0, x0, y1, x1, y, last, n, runs = 0;
    UndoMark *m;
    const Doc *d = e->doc;

    if (!can_play(e))
        return;
    if (!edit_sel_active(e)) {
        editor_set_msg(e, MSG_TTL_MS, "%s", tr("Select the lines first"));
        return;
    }
    edit_sel_range(e, &y0, &x0, &y1, &x1);
    if (x1 == 0 && y1 > y0)
        y1--;                           /* a selection that ends at the start of a line */
    m = marks_take(e, &n);
    e->sel_on = 0;
    /* the lines after the last one stay as many: they say where it is now */
    last = e->buf->nlines - 1 - y1;
    for (y = y0; e->doc == d && !e->quit && runs < MACRO_REPEAT_MAX; runs++) {
        size_t before = e->buf->nlines;
        long next;

        if (y >= e->buf->nlines || e->buf->nlines - 1 - y < last)
            break;
        e->cy = y;
        e->cx = 0;
        e->sel_on = 0;
        play_once(e);
        if (e->doc != d)
            break;
        /* the next line, after those the macro made (or where those it took away were) */
        next = (long)y + 1 + (long)e->buf->nlines - (long)before;
        if (next < 0)
            break;
        y = (size_t)next;
    }
    marks_merge(e, m, n);
    editor_set_msg(e, MSG_TTL_MS, tr("Macro played on %zu lines"), runs);
}

/* ---- named macros ------------------------------------------------------- */

static char *macro_dir(const Editor *e)
{
    size_t n;
    char *p;

    if (!e->cfgdir)
        return NULL;
    n = strlen(e->cfgdir) + 8;
    p = xmalloc(n);
    snprintf(p, n, "%s/macros", e->cfgdir);
    return p;
}

static char *macro_path(const Editor *e, const char *name)
{
    char *dir = macro_dir(e), *p;
    size_t n;

    if (!dir)
        return NULL;
    n = strlen(dir) + strlen(name) + 8;
    p = xmalloc(n);
    snprintf(p, n, "%s/%s.macro", dir, name);
    free(dir);
    return p;
}

void editor_cmd_macro_save(Editor *e)
{
    char name[64], *path, *text;
    size_t n, i;
    FILE *f;
    int ok;

    if (e->mlast.n == 0) {
        editor_set_msg(e, MSG_TTL_MS, "%s", tr("No macro: F9 records one"));
        return;
    }
    if (!e->cfgdir) {
        editor_set_err(e, MSG_TTL_MS, "%s", tr("No configuration folder (HOME is not set)"));
        return;
    }
    if (!editor_prompt(e, tr("Name of the macro: "), "", name, sizeof name))
        return;
    for (i = 0; name[i]; i++)
        if (name[i] == '/' || name[i] == '\\' || name[i] == ':')
            break;
    if (name[i] || name[0] == '.') {
        editor_set_err(e, MSG_TTL_MS, "%s", tr("A name without / \\ : and not starting with ."));
        return;
    }
    path = macro_path(e, name);
    f = fopen(path, "r");
    if (f) {
        fclose(f);
        if (editor_ask(e, tr("The macro exists: replace it? (y/n)"), "sn") != 's') {
            free(path);
            return;
        }
    }
    {
        char *dir = macro_dir(e);

        sys_mkdir(e->cfgdir, 0755);
        sys_mkdir(dir, 0755);
        free(dir);
    }
    macro_format(&e->mlast, &text, &n);
    f = fopen(path, "wb");
    ok = f && fwrite(text, 1, n, f) == n;
    ok = f && fclose(f) == 0 && ok;
    if (ok)
        editor_set_msg(e, MSG_TTL_MS, tr("Macro «%s» saved"), name);
    else
        editor_set_err(e, MSG_TTL_MS, tr("cannot write %s: %s"), path, strerror(errno));
    free(text);
    free(path);
}

static int name_cmp(const void *a, const void *b)
{
    return strcmp(*(char *const *)a, *(char *const *)b);
}

/* Opens the list of the macros kept; sel: the name to highlight (or NULL). */
static void list_open(Editor *e, const char *sel)
{
    char *dir = macro_dir(e), **names = NULL;
    size_t n = 0, cap = 0, i;
    DIR *d = dir ? opendir(dir) : NULL;
    struct dirent *de;

    while (d && (de = readdir(d))) {
        size_t l = strlen(de->d_name);

        if (l <= 6 || strcmp(de->d_name + l - 6, ".macro") != 0 || de->d_name[0] == '.')
            continue;
        if (n == cap) {
            cap = cap ? cap * 2 : 16;
            names = xrealloc(names, cap * sizeof *names);
        }
        names[n++] = xstrndup(de->d_name, l - 6);
    }
    if (d)
        closedir(d);
    free(dir);
    if (n == 0) {
        free(names);
        if (e->picker.on)
            picker_close(&e->picker);
        editor_set_msg(e, MSG_TTL_MS, "%s", tr("No macro saved: Save macro… keeps the last one"));
        return;
    }
    qsort(names, n, sizeof *names, name_cmp);
    picker_open(&e->picker, tr("Macro"));
    e->picker_kind = PK_MACROS;
    for (i = 0; i < n; i++) {
        picker_add(&e->picker, names[i]);
        free(names[i]);
    }
    free(names);
    picker_filter(&e->picker);
    for (i = 0; sel && i < e->picker.nitems; i++)
        if (strcmp(e->picker.items[i], sel) == 0)
            picker_select_item(&e->picker, i);
}

void editor_cmd_macro_list(Editor *e)
{
    if (!e->cfgdir) {
        editor_set_err(e, MSG_TTL_MS, "%s", tr("No configuration folder (HOME is not set)"));
        return;
    }
    list_open(e, NULL);
}

/* Reads the macro called name into the last one. Returns 0, or -1 (said). */
static int load(Editor *e, const char *name)
{
    char *path = macro_path(e, name), err[200];
    FILE *f = fopen(path, "rb");
    SBuf t = SBUF_INIT;
    Macro m;
    size_t line;
    char buf[4096];
    size_t got;

    if (!f) {
        editor_set_err(e, MSG_TTL_MS, tr("cannot read %s: %s"), path, strerror(errno));
        free(path);
        return -1;
    }
    while ((got = fread(buf, 1, sizeof buf, f)) > 0)
        sbuf_add(&t, buf, got);
    fclose(f);
    memset(&m, 0, sizeof m);
    if (macro_parse(&m, t.p ? t.p : "", t.len, &line, err, sizeof err) < 0) {
        editor_set_err(e, MSG_TTL_MS, "%s:%zu: %s", path, line, err);
        macro_free(&m);
        sbuf_free(&t);
        free(path);
        return -1;
    }
    macro_copy(&e->mlast, &m);
    macro_free(&m);
    sbuf_free(&t);
    free(path);
    return 0;
}

void editor_macro_pick(Editor *e, size_t idx)
{
    char *name;

    if (idx >= e->picker.nitems)
        return;
    name = xstrdup(e->picker.items[idx]);
    picker_close(&e->picker);
    if (e->mrec_on || e->mplay) {
        can_play(e);                    /* says why not */
        free(name);
        return;
    }
    if (load(e, name) == 0) {
        editor_set_msg(e, MSG_TTL_MS, tr("Macro «%s» (Shift+F9 plays it again)"), name);
        editor_macro_play_times(e, 1);
    }
    free(name);
}

int editor_macro_list_key(Editor *e, Key k)
{
    long idx;
    char *name, *path;

    if (e->picker_kind != PK_MACROS || k.code != KEY_DEL || k.mods)
        return 0;
    idx = picker_chosen(&e->picker);
    if (idx < 0)
        return 1;
    name = xstrdup(e->picker.items[idx]);
    path = macro_path(e, name);
    if (path && editor_ask(e, tr("Delete the macro? (y/n)"), "sn") == 's') {
        if (remove(path) != 0)
            editor_set_err(e, MSG_TTL_MS, tr("cannot delete %s: %s"), path, strerror(errno));
        list_open(e, NULL);
    }
    free(path);
    free(name);
    return 1;
}
