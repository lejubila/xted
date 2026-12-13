/* The folders of "Save as": Tab in its prompt opens a list (PK_SAVEDIR) to walk the folders
 * and pick where the file goes; the chosen path goes back into the prompt. */
#include "editor.h"
#include "files.h"
#include "i18n.h"
#include "lineedit.h"
#include "sys.h"
#include "util.h"

#include <dirent.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#ifndef PATH_MAX
#define PATH_MAX 4096
#endif

/* What a row of the list is */
enum { SD_QUERY, SD_HERE, SD_UP, SD_DIR, SD_FILE };

typedef struct {
    char *name;
    int kind;
} SdItem;

struct SaveDir {
    char dir[PATH_MAX];         /* the folder listed, absolute, without a final '/' but "/" */
    char name[256];             /* the file name the prompt had */
    SdItem *it;
    size_t n;
    char *result;               /* the path chosen, NULL until then */
};

static void items_free(struct SaveDir *s)
{
    size_t i;

    for (i = 0; i < s->n; i++)
        free(s->it[i].name);
    free(s->it);
    s->it = NULL;
    s->n = 0;
}

/* "/" or "C:/": no folder above it */
static int is_root(const char *dir)
{
    size_t n = strlen(dir);

    return n <= 1 || (n == 3 && dir[1] == ':' && dir[2] == '/');
}

static void parent_of(char *dir)
{
    char *slash = strrchr(dir, '/');

    if (is_root(dir) || !slash)
        return;
    if (slash == dir)
        slash[1] = '\0';                /* "/home" -> "/" */
    else if (slash == dir + 2 && dir[1] == ':')
        slash[1] = '\0';                /* "C:/Users" -> "C:/" */
    else
        *slash = '\0';
}

static void set_dir(struct SaveDir *s, const char *dir)
{
    char real[PATH_MAX];
    size_t n;

    if (sys_realpath(dir, real))
        dir = real;
    snprintf(s->dir, sizeof s->dir, "%s", dir);
    n = strlen(s->dir);
    while (n > 1 && s->dir[n - 1] == '/' && !(n == 3 && s->dir[1] == ':'))
        s->dir[--n] = '\0';
}

static int is_dir(const char *path)
{
    struct stat st;

    return stat(path, &st) == 0 && S_ISDIR(st.st_mode);
}

/* Folders first, then files; within each, the hidden ones (".config") last */
static int cmp_item(const void *a, const void *b)
{
    const SdItem *x = a, *y = b;
    const char *p = x->name, *q = y->name;

    if (x->kind != y->kind)
        return x->kind - y->kind;
    if ((p[0] == '.') != (q[0] == '.'))
        return p[0] == '.' ? 1 : -1;
    for (; *p && *q; p++, q++) {
        int c = (*p >= 'A' && *p <= 'Z' ? *p + 32 : *p) - (*q >= 'A' && *q <= 'Z' ? *q + 32 : *q);

        if (c)
            return c;
    }
    return (unsigned char)*p - (unsigned char)*q;
}

static void add(struct SaveDir *s, size_t *cap, const char *name, int kind)
{
    if (s->n == *cap) {
        *cap = *cap ? *cap * 2 : 64;
        s->it = xrealloc(s->it, *cap * sizeof *s->it);
    }
    s->it[s->n].name = xstrdup(name);
    s->it[s->n++].kind = kind;
}

/* Reads the folder into the list and shows it; sel_name, if found, is highlighted. */
static void fill(Editor *e, const char *sel_name)
{
    struct SaveDir *s = e->sdir;
    Picker *p = &e->picker;
    size_t cap = 0, first, i, pick = 1;
    char label[PATH_MAX + 64];
    DIR *d;
    struct dirent *de;

    items_free(s);
    add(s, &cap, "", SD_QUERY);
    add(s, &cap, "", SD_HERE);
    if (!is_root(s->dir))
        add(s, &cap, "..", SD_UP);
    first = s->n;
    d = opendir(s->dir);
    if (!d)
        editor_set_err(e, MSG_TTL_MS, tr("Cannot read the folder %s"), s->dir);
    while (d && (de = readdir(d)) != NULL) {
        char *full;

        if (strcmp(de->d_name, ".") == 0 || strcmp(de->d_name, "..") == 0)
            continue;
        full = files_join(s->dir, de->d_name);
        add(s, &cap, de->d_name, is_dir(full) ? SD_DIR : SD_FILE);
        free(full);
    }
    if (d)
        closedir(d);
    qsort(s->it + first, s->n - first, sizeof *s->it, cmp_item);

    picker_open(p, tr("Save as"));
    e->picker_kind = PK_SAVEDIR;
    p->free_row = 1;
    for (i = 0; i < s->n; i++) {
        const char *sep = strcmp(s->dir, "/") == 0 || (strlen(s->dir) == 3 && s->dir[1] == ':')
                              ? "" : "/";

        switch (s->it[i].kind) {
        case SD_QUERY:
            snprintf(label, sizeof label, tr("Save in %s%s:"), s->dir, sep);
            break;
        case SD_HERE:
            snprintf(label, sizeof label, s->name[0] ? tr("Save here: %s%s%s")
                                                     : tr("This folder: %s%s%s"),
                     s->dir, sep, s->name);
            break;
        case SD_UP:
            snprintf(label, sizeof label, "../");
            break;
        case SD_DIR:
            snprintf(label, sizeof label, "%s/", s->it[i].name);
            break;
        default:
            snprintf(label, sizeof label, "%s", s->it[i].name);
        }
        picker_add(p, label);
        if (sel_name && s->it[i].kind == SD_DIR && strcmp(s->it[i].name, sel_name) == 0)
            pick = i;
    }
    picker_filter(p);
    picker_select_item(p, pick);
}

/* A query that matches rows: the first of them is highlighted, not the query's own row (Enter
 * then goes into a folder typed in part; the arrow up still reaches the new name). */
static void refilter(Picker *p)
{
    picker_filter(p);
    if (p->qlen && p->nshown > 1)
        p->sel = 1;
}

static void choose(Editor *e, const char *name)
{
    struct SaveDir *s = e->sdir;

    free(s->result);
    s->result = files_join(s->dir, name);
    picker_close(&e->picker);
}

static void enter(Editor *e, const char *sub)
{
    char *path = files_join(e->sdir->dir, sub);

    set_dir(e->sdir, path);
    free(path);
    fill(e, NULL);
}

static void up(Editor *e)
{
    char from[PATH_MAX];
    const char *slash = strrchr(e->sdir->dir, '/');

    snprintf(from, sizeof from, "%s", slash ? slash + 1 : "");
    parent_of(e->sdir->dir);
    fill(e, from);                      /* the folder just left stays highlighted */
}

static void new_folder(Editor *e)
{
    char name[256], *path;

    if (editor_prompt(e, tr("New folder: "), NULL, name, sizeof name) == 0)
        return;
    path = files_join(e->sdir->dir, name);
    if (sys_mkdir(path, 0777) != 0) {
        editor_set_err(e, MSG_TTL_MS, tr("Cannot create the folder %s"), name);
        free(path);
        return;
    }
    set_dir(e->sdir, path);
    free(path);
    fill(e, NULL);
}

int editor_savedir_key(Editor *e, Key k)
{
    struct SaveDir *s = e->sdir;
    Picker *p = &e->picker;
    long idx;

    if (!s || !p->on || e->picker_kind != PK_SAVEDIR)
        return 0;
    if (k.code == KEY_ENTER) {
        idx = picker_chosen(p);
        if (idx < 0 || (size_t)idx >= s->n)
            return 1;
        switch (s->it[idx].kind) {
        case SD_QUERY: {
            char q[PICKER_QMAX];

            snprintf(q, sizeof q, "%.*s", (int)p->qlen, p->query);
            choose(e, q);
            break;
        }
        case SD_HERE:
            choose(e, s->name);
            break;
        case SD_UP:
            up(e);
            break;
        case SD_DIR:
            enter(e, s->it[idx].name);
            break;
        default:
            choose(e, s->it[idx].name);
        }
        return 1;
    }
    if (k.code == KEY_INS && !k.mods) {
        new_folder(e);
        return 1;
    }
    if (k.code == KEY_BACKSPACE && !k.mods && p->qlen == 0) {
        up(e);
        return 1;
    }
    if (k.code == KEY_ESC) {
        picker_close(p);
        return 1;
    }
    if (k.code == KEY_UP || k.code == KEY_DOWN || k.code == KEY_PGUP || k.code == KEY_PGDN ||
        k.code == KEY_MOUSE)
        return 0;
    if (editor_field_key(e, p->query, sizeof p->query, &p->qlen, &p->qback, k) == LE_CHANGED)
        refilter(p);
    return 1;
}

int editor_savedir_is_file(const Editor *e, size_t item)
{
    return e->sdir && item < e->sdir->n && e->sdir->it[item].kind == SD_FILE;
}

int editor_save_browse(Editor *e, char *path, size_t cap)
{
    struct SaveDir *s = xmalloc(sizeof *s);
    char cwd[PATH_MAX], *full, *label = xstrdup(e->prompt_label), *text = xstrdup(e->prompt_text);
    size_t back = e->prompt_back;
    int prompt_was = e->prompt_on, browse_was = e->prompt_browse, ok = 0;

    memset(s, 0, sizeof *s);
    e->sdir = s;
    /* where to start: the folder of the path typed (relative to the working folder), or the
     * nearest one above it that exists */
    if (!sys_realpath(".", cwd))
        snprintf(cwd, sizeof cwd, ".");
    full = path[0] == '\0' ? xstrdup(cwd) : sys_is_abs(path) ? xstrdup(path)
                                                             : files_join(cwd, path);
    {
        size_t n = strlen(full);

        if (n > 0 && full[n - 1] != '/' && !is_dir(full)) {
            const char *slash = strrchr(full, '/');

            snprintf(s->name, sizeof s->name, "%s", slash ? slash + 1 : full);
        }
    }
    snprintf(s->dir, sizeof s->dir, "%s", full);
    free(full);
    if (s->name[0])
        parent_of(s->dir);
    while (!is_dir(s->dir) && !is_root(s->dir))
        parent_of(s->dir);
    set_dir(s, s->dir);

    e->prompt_on = 0;
    e->prompt_browse = 0;               /* the prompt of a new folder is not a path to save */
    fill(e, NULL);
    while (e->picker.on && e->picker_kind == PK_SAVEDIR) {
        Key k;

        if (editor_next_key(e, &k) < 0)
            break;
        editor_key(e, k);
    }
    if (e->picker.on && e->picker_kind == PK_SAVEDIR)
        picker_close(&e->picker);
    /* the prompt of a new folder used the same fields */
    e->prompt_on = prompt_was;
    e->prompt_browse = browse_was;
    snprintf(e->prompt_label, sizeof e->prompt_label, "%s", label);
    snprintf(e->prompt_text, sizeof e->prompt_text, "%s", text);
    e->prompt_len = strlen(e->prompt_text);
    e->prompt_back = back;
    free(label);
    free(text);
    if (s->result) {
        snprintf(path, cap, "%s", s->result);
        ok = 1;
    }
    items_free(s);
    free(s->result);
    free(s);
    e->sdir = NULL;
    return ok;
}
