/* The list of recent.h. */

#include "recent.h"
#include "sys.h"
#include "util.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#define MAGIC "xted-recent 1"

char *recent_file(void)
{
    return recent_state_file("recent");
}

char *recent_state_file(const char *name)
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
        return NULL;
    }
    sbuf_add(&b, "", 1);
    base = sbuf_steal(&b);
    app = app_dir(base);
    /* each level, as the state folder itself may be missing */
    sys_mkdir(base, 0700);
    sys_mkdir(app, 0700);
    sbuf_adds(&b, app);
    sbuf_adds(&b, "/");
    sbuf_adds(&b, name);
    sbuf_add(&b, "", 1);
    free(base);
    free(app);
    return sbuf_steal(&b);
}

static void add(Recent *r, const char *path, size_t y, size_t x)
{
    if (r->n == r->cap) {
        r->cap = r->cap ? r->cap * 2 : 16;
        r->e = xrealloc(r->e, r->cap * sizeof *r->e);
    }
    r->e[r->n].path = xstrdup(path);
    r->e[r->n].y = y;
    r->e[r->n].x = x;
    r->n++;
}

void recent_load(const char *file, Recent *r)
{
    FILE *f = fopen(file, "r");
    char line[8192];

    memset(r, 0, sizeof *r);
    if (!f)
        return;
    if (!fgets(line, sizeof line, f) || strncmp(line, MAGIC, strlen(MAGIC)) != 0) {
        fclose(f);
        return;
    }
    while (fgets(line, sizeof line, f) && r->n < RECENT_MAX) {
        size_t len = strlen(line), y, x, k;
        int off = 0;

        while (len > 0 && (line[len - 1] == '\n' || line[len - 1] == '\r'))
            line[--len] = '\0';
        if (sscanf(line, "%zu\t%zu\t%n", &y, &x, &off) < 2 || off <= 0 || !line[off])
            continue;
        for (k = 0; k < r->n && strcmp(r->e[k].path, line + off) != 0; k++)
            ;
        if (k == r->n)
            add(r, line + off, y, x);
    }
    fclose(f);
}

void recent_put(Recent *r, const char *path, const size_t *pos)
{
    size_t k, y = 0, x = 0;

    for (k = 0; k < r->n && strcmp(r->e[k].path, path) != 0; k++)
        ;
    if (k < r->n) {
        y = r->e[k].y;
        x = r->e[k].x;
        free(r->e[k].path);
        memmove(r->e + k, r->e + k + 1, (r->n - k - 1) * sizeof *r->e);
        r->n--;
    }
    if (pos) {
        y = pos[0];
        x = pos[1];
    }
    add(r, path, y, x);
    /* the newest first */
    {
        RecentEntry top = r->e[r->n - 1];

        memmove(r->e + 1, r->e, (r->n - 1) * sizeof *r->e);
        r->e[0] = top;
    }
}

int recent_save(const char *file, const Recent *r)
{
    size_t i, pl = strlen(file) + 8;
    char *tmp = xmalloc(pl);
    FILE *f;
    int ok;

    snprintf(tmp, pl, "%s.new", file);
    f = fopen(tmp, "w");
    if (!f) {
        free(tmp);
        return -1;
    }
    ok = fprintf(f, "%s\n", MAGIC) > 0;
    for (i = 0; i < r->n && i < RECENT_MAX && ok; i++)
        ok = fprintf(f, "%zu\t%zu\t%s\n", r->e[i].y, r->e[i].x, r->e[i].path) > 0;
    ok = fclose(f) == 0 && ok;
    if (!ok || sys_rename(tmp, file) != 0) {
        remove(tmp);
        free(tmp);
        return -1;
    }
    free(tmp);
    return 0;
}

int recent_note(const char *file, const char *path, const size_t *pos)
{
    Recent r;
    int ok;

    recent_load(file, &r);
    recent_put(&r, path, pos);
    ok = recent_save(file, &r);
    recent_free(&r);
    return ok;
}

void recent_free(Recent *r)
{
    size_t i;

    for (i = 0; i < r->n; i++)
        free(r->e[i].path);
    free(r->e);
    memset(r, 0, sizeof *r);
}
