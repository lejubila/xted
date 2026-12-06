#include "sys.h"
#include "session.h"
#include "util.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define MAGIC "xted-session 1"
#define MAGIC_OLD "ked-session 1"     /* written before the editor was renamed */

char *session_file(void)
{
    const char *state = getenv("XDG_STATE_HOME"), *home = getenv("HOME");
    char cwd[4096], *key, *out, *base, *dir;
    SBuf b = SBUF_INIT;
    size_t i;

    if (!sys_getcwd(cwd, sizeof cwd))
        return NULL;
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
    dir = app_dir(base);
    free(base);
    key = xstrdup(cwd);
    for (i = 0; key[i]; i++)
#ifdef _WIN32
        /* C:/dir: a ':' in a name is a stream of NTFS, not a file */
        if (key[i] == '/' || key[i] == ':')
#else
        if (key[i] == '/')
#endif
            key[i] = '%';
    sbuf_adds(&b, dir);
    sbuf_adds(&b, "/sessions/");
    sbuf_adds(&b, key);
    sbuf_add(&b, "", 1);
    out = sbuf_steal(&b);
    free(key);
    free(dir);
    return out;
}

void session_add(Session *s, const char *path, size_t y, size_t x, size_t rowoff)
{
    if (s->n == s->cap) {
        s->cap = s->cap ? s->cap * 2 : 8;
        s->e = xrealloc(s->e, s->cap * sizeof *s->e);
    }
    s->e[s->n].path = xstrdup(path);
    s->e[s->n].y = y;
    s->e[s->n].x = x;
    s->e[s->n].rowoff = rowoff;
    s->e[s->n].hex = 0;
    s->e[s->n].hoff = s->e[s->n].htop = 0;
    s->n++;
}

static char *dup_bytes(const char *p, size_t n)
{
    char *d = xmalloc(n + 1);

    if (n)
        memcpy(d, p, n);
    d[n] = '\0';
    return d;
}

void session_set_chat(Session *s, long ctx, const char *conv, size_t convlen, const char *text,
                      size_t textlen, const char *draft, size_t draftlen)
{
    free(s->conv);
    free(s->chat_text);
    free(s->draft);
    s->draft = dup_bytes(draft, draftlen);
    s->draftlen = draftlen;
    s->chat = 1;
    s->chat_ctx = ctx;
    s->conv = dup_bytes(conv, convlen);
    s->convlen = convlen;
    s->chat_text = dup_bytes(text, textlen);
    s->chat_textlen = textlen;
}

/* mkdir -p for the directory part of path. */
static int make_parents(const char *path)
{
    char *p = xstrdup(path);
    size_t i;
    int r = 0;

    for (i = 1; p[i]; i++) {
        if (p[i] != '/')
            continue;
        p[i] = '\0';
        if (sys_mkdir(p, 0700) < 0 && errno != EEXIST)
            r = -1;
        p[i] = '/';
    }
    free(p);
    return r;
}

int session_save(const char *file, const Session *s)
{
    FILE *f;
    size_t i;

    if (s->n == 0) {
        unlink(file);
        return 0;
    }
    if (make_parents(file) < 0)
        return -1;
    f = fopen(file, "w");
    if (!f)
        return -1;
    fprintf(f, "%s\nactive %zu\nsidebar %d\n", MAGIC, s->active, s->sidebar);
    if (s->layout)
        fprintf(f, "activewin %zu\nlayout %s\n", s->activewin, s->layout);
    for (i = 0; i < s->n; i++) {
        fprintf(f, "buf\t%zu\t%zu\t%zu\t%s\n", s->e[i].y, s->e[i].x, s->e[i].rowoff,
                s->e[i].path);
        /* a line of its own after the file's: an older xted leaves it and opens the text */
        if (s->e[i].hex)
            fprintf(f, "hex\t%zu\t%zu\n", s->e[i].hoff, s->e[i].htop);
    }
    /* the chat last, as counted bytes: its text has any character, newlines too */
    if (s->chat) {
        fprintf(f, "chat\t%ld\t%zu\t%zu\t%zu\n", s->chat_ctx, s->convlen, s->chat_textlen,
                s->draftlen);
        fwrite(s->conv, 1, s->convlen, f);
        fwrite(s->chat_text, 1, s->chat_textlen, f);
        fwrite(s->draft, 1, s->draftlen, f);
    }
    return fclose(f) == 0 ? 0 : -1;
}

int session_load(const char *file, Session *s)
{
    FILE *f = fopen(file, "r");
    char line[8192];

    memset(s, 0, sizeof *s);
    if (!f)
        return -1;
    if (!fgets(line, sizeof line, f) || (strncmp(line, MAGIC, strlen(MAGIC)) != 0 &&
                                         strncmp(line, MAGIC_OLD, strlen(MAGIC_OLD)) != 0)) {
        fclose(f);
        return -1;
    }
    while (fgets(line, sizeof line, f)) {
        size_t len = strlen(line);
        size_t y, x, ro;
        int off = 0;

        while (len > 0 && (line[len - 1] == '\n' || line[len - 1] == '\r'))
            line[--len] = '\0';
        if (strncmp(line, "active ", 7) == 0) {
            s->active = (size_t)strtoul(line + 7, NULL, 10);
        } else if (strncmp(line, "activewin ", 10) == 0) {
            s->activewin = (size_t)strtoul(line + 10, NULL, 10);
        } else if (strncmp(line, "sidebar ", 8) == 0) {
            s->sidebar = atoi(line + 8);
        } else if (strncmp(line, "layout ", 7) == 0) {
            free(s->layout);
            s->layout = xstrdup(line + 7);
        } else if (strncmp(line, "chat\t", 5) == 0) {
            long ctx;
            size_t cl, tl, dl = 0;

            /* the length of the draft came later: a session of 0.20 has three numbers */
            if (sscanf(line + 5, "%ld\t%zu\t%zu\t%zu", &ctx, &cl, &tl, &dl) >= 3 &&
                cl < (1u << 30) && tl < (1u << 30) && dl < (1u << 30)) {
                char *c = xmalloc(cl + 1), *t = xmalloc(tl + 1), *d = xmalloc(dl + 1);

                if (fread(c, 1, cl, f) == cl && fread(t, 1, tl, f) == tl &&
                    fread(d, 1, dl, f) == dl)
                    session_set_chat(s, ctx, c, cl, t, tl, d, dl);
                free(c);
                free(t);
                free(d);
            }
            break;                      /* the bytes of the chat end the file */
        } else if (strncmp(line, "hex\t", 4) == 0 && s->n > 0) {
            if (sscanf(line + 4, "%zu\t%zu", &y, &x) == 2) {
                s->e[s->n - 1].hex = 1;
                s->e[s->n - 1].hoff = y;
                s->e[s->n - 1].htop = x;
            }
        } else if (sscanf(line, "buf\t%zu\t%zu\t%zu\t%n", &y, &x, &ro, &off) >= 3 && off > 0 &&
                   line[off]) {
            session_add(s, line + off, y, x, ro);
        }
    }
    fclose(f);
    if (s->active >= s->n)
        s->active = 0;
    return 0;
}

void session_free(Session *s)
{
    size_t i;

    for (i = 0; i < s->n; i++)
        free(s->e[i].path);
    free(s->e);
    free(s->layout);
    free(s->conv);
    free(s->chat_text);
    free(s->draft);
    memset(s, 0, sizeof *s);
}
