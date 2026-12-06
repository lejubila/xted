/* The commands of cmdhist.h. */

#include "cmdhist.h"
#include "sys.h"
#include "util.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAGIC "xted-commands 1"

typedef struct {
    int kind;
    char *cmd;
} Entry;

/* Every entry of the file, in its order; n is set. */
static Entry *read_all(const char *file, size_t *n)
{
    FILE *f = fopen(file, "r");
    Entry *v = NULL;
    size_t cap = 0;
    char line[4096];

    *n = 0;
    if (!f)
        return NULL;
    if (!fgets(line, sizeof line, f) || strncmp(line, MAGIC, strlen(MAGIC)) != 0) {
        fclose(f);
        return NULL;
    }
    while (fgets(line, sizeof line, f)) {
        char *tab = strchr(line, '\t'), *end;
        size_t len = strlen(line);

        if (len > 0 && line[len - 1] == '\n')
            line[--len] = '\0';
        if (!tab || !tab[1])
            continue;
        if (*n == cap) {
            cap = cap ? cap * 2 : 16;
            v = xrealloc(v, cap * sizeof *v);
        }
        v[*n].kind = (int)strtol(line, &end, 10);
        if (end != tab)
            continue;
        v[(*n)++].cmd = xstrdup(tab + 1);
    }
    fclose(f);
    return v;
}

static void free_all(Entry *v, size_t n)
{
    size_t i;

    for (i = 0; i < n; i++)
        free(v[i].cmd);
    free(v);
}

size_t cmdhist_load(const char *file, int kind, char **out, size_t max)
{
    size_t n, i, k = 0;
    Entry *v = read_all(file, &n);

    for (i = 0; i < n; i++)
        if (v[i].kind == kind && k < max) {
            out[k++] = v[i].cmd;
            v[i].cmd = NULL;
        }
    free_all(v, n);
    return k;
}

int cmdhist_note(const char *file, int kind, const char *cmd, int add)
{
    size_t n, i, pl = strlen(file) + 8, seen[8] = { 0 };
    Entry *v = read_all(file, &n);
    char *tmp = xmalloc(pl);
    FILE *f;
    int ok;

    snprintf(tmp, pl, "%s.new", file);
    f = fopen(tmp, "w");
    if (!f) {
        free(tmp);
        free_all(v, n);
        return -1;
    }
    ok = fprintf(f, "%s\n", MAGIC) > 0;
    if (add) {
        ok = ok && fprintf(f, "%d\t%s\n", kind, cmd) > 0;
        seen[kind & 7]++;
    }
    for (i = 0; i < n && ok; i++) {
        if (v[i].kind == kind && strcmp(v[i].cmd, cmd) == 0)
            continue;                       /* no copies: the one on top is the newest */
        if (v[i].kind < 0 || v[i].kind > 7 || seen[v[i].kind]++ >= CMDHIST_MAX)
            continue;
        ok = fprintf(f, "%d\t%s\n", v[i].kind, v[i].cmd) > 0;
    }
    ok = fclose(f) == 0 && ok;
    free_all(v, n);
    if (!ok || sys_rename(tmp, file) != 0) {
        remove(tmp);
        free(tmp);
        return -1;
    }
    free(tmp);
    return 0;
}
