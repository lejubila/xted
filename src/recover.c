/* The store of recover.h: the folder, the locks this xted holds and the copies. */

#include "recover.h"
#include "sys.h"
#include "unsaved.h"
#include "util.h"

#include <dirent.h>
#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define MAGIC "xted-recover 1"

typedef struct {
    char key[RECOVER_KEY];
    intptr_t h;
} Held;

static Held *held;
static size_t nheld, capheld;

static char *folder(void)
{
    return unsaved_folder("recover");
}

/* The file of key with the extension ext ("txt", "lock"), malloc'd, or NULL. */
static char *file_of(const char *key, const char *ext)
{
    char *dir = folder(), *p;
    size_t n;

    if (!dir)
        return NULL;
    n = strlen(dir) + RECOVER_KEY + strlen(ext) + 4;
    p = xmalloc(n);
    snprintf(p, n, "%s/%s.%s", dir, key, ext);
    free(dir);
    return p;
}

static char *dup_n(const char *s, size_t n)
{
    char *r = xmalloc(n + 1);

    memcpy(r, s, n);
    r[n] = '\0';
    return r;
}

static long find_held(const char *key)
{
    size_t i;

    for (i = 0; i < nheld; i++)
        if (strcmp(held[i].key, key) == 0)
            return (long)i;
    return -1;
}

int recover_key(const char *path, char key[RECOVER_KEY])
{
    char *abs = sys_realpath(path, NULL);
    uint64_t h = 14695981039346656037ULL;
    const unsigned char *s;

    if (strchr(path, '\n'))
        return -1;
    if (!abs) {
        /* a file not made yet: its folder made absolute, then its name */
        const char *slash = strrchr(path, '/');
        char *dir = slash ? dup_n(path, (size_t)(slash - path)) : NULL, cwd[PATH_MAX];
        char *rd = dir ? sys_realpath(dir[0] ? dir : "/", NULL) : NULL;
        SBuf b = SBUF_INIT;

        if (rd)
            sbuf_adds(&b, rd);
        else if (!slash && sys_getcwd(cwd, sizeof cwd))
            sbuf_adds(&b, cwd);
        else if (slash)
            sbuf_add(&b, path, (size_t)(slash - path));
        sbuf_adds(&b, "/");
        sbuf_adds(&b, slash ? slash + 1 : path);
        sbuf_add(&b, "", 1);
        abs = sbuf_steal(&b);
        free(rd);
        free(dir);
    }
    for (s = (const unsigned char *)abs; *s; s++) {
        h ^= *s;
        h *= 1099511628211ULL;
    }
    free(abs);
    snprintf(key, RECOVER_KEY, "%016llx", (unsigned long long)h);
    return 0;
}

int recover_lock(const char *key)
{
    char *p;
    intptr_t h;

    if (find_held(key) >= 0)
        return 0;
    p = file_of(key, "lock");
    if (!p)
        return -1;
    h = sys_lock_take(p);
    free(p);
    if (h == -1)
        return -1;
    if (nheld == capheld) {
        capheld = capheld ? capheld * 2 : 8;
        held = xrealloc(held, capheld * sizeof *held);
    }
    memcpy(held[nheld].key, key, RECOVER_KEY);
    held[nheld++].h = h;
    return 0;
}

int recover_held(const char *key)
{
    return find_held(key) >= 0;
}

static int exists(const char *path)
{
    FILE *f = fopen(path, "rb");

    if (f)
        fclose(f);
    return f != NULL;
}

void recover_unlock(const char *key, int drop)
{
    long i = find_held(key);
    char *txt = file_of(key, "txt"), *lock = file_of(key, "lock");

    if (txt && drop)
        remove(txt);
    /* on Windows a file that is open cannot be removed: the lock first there */
#ifdef _WIN32
    if (i >= 0)
        sys_lock_drop(held[i].h);
#endif
    if (lock && i >= 0 && txt && !exists(txt))
        remove(lock);
#ifndef _WIN32
    if (i >= 0)
        sys_lock_drop(held[i].h);
#endif
    if (i >= 0)
        held[i] = held[--nheld];
    free(txt);
    free(lock);
}

void recover_release_all(void)
{
    while (nheld > 0) {
        char key[RECOVER_KEY];

        memcpy(key, held[nheld - 1].key, RECOVER_KEY);
        recover_unlock(key, 0);
    }
    free(held);
    held = NULL;
    capheld = 0;
}

int recover_write(const char *key, const RecoverInfo *in, const char *text, size_t n)
{
    char *p = file_of(key, "txt"), *tmp;
    size_t pl;
    FILE *f;
    int ok;

    if (!p)
        return -1;
    pl = strlen(p) + 8;
    tmp = xmalloc(pl);
    snprintf(tmp, pl, "%s.new", p);
    f = fopen(tmp, "wb");
    ok = f != NULL;
    if (f) {
        /* "hex" after the cursor only for the bytes: the text's header stays as it was */
        fprintf(f, MAGIC "\n%s\n%lld %lld %lld %zu %zu%s\n", in->path, in->when, in->mtime,
                in->size, in->y, in->x, in->hex ? " hex" : "");
        ok = (n == 0 || fwrite(text, 1, n, f) == n) && fflush(f) == 0 && sys_fsync(fileno(f)) == 0;
        ok = fclose(f) == 0 && ok;
    }
    if (!ok || sys_rename(tmp, p) != 0) {
        remove(tmp);
        ok = 0;
    }
    free(tmp);
    free(p);
    return ok ? 0 : -1;
}

/* The next line of s (up to its end e) in out, without the newline; NULL when there is none. */
static const char *take_line(const char *s, const char *e, char **out)
{
    const char *nl = memchr(s, '\n', (size_t)(e - s));

    if (!nl)
        return NULL;
    *out = dup_n(s, (size_t)(nl - s));
    return nl + 1;
}

int recover_read(const char *key, RecoverInfo *out, char **text, size_t *n)
{
    char *p = file_of(key, "txt"), *line = NULL;
    FILE *f;
    SBuf b = SBUF_INIT;
    char chunk[8192];
    size_t got;
    const char *s, *e;
    long long y, x;
    int ok = 0;

    memset(out, 0, sizeof *out);
    if (!p)
        return -1;
    f = fopen(p, "rb");
    free(p);
    if (!f)
        return -1;
    /* the header only, when the text is not wanted */
    while ((got = fread(chunk, 1, sizeof chunk, f)) > 0) {
        sbuf_add(&b, chunk, got);
        if (!text && b.len >= sizeof chunk)
            break;
    }
    fclose(f);
    s = b.p;
    e = b.p + b.len;
    if (s && (s = take_line(s, e, &line)) != NULL && strcmp(line, MAGIC) == 0) {
        free(line);
        line = NULL;
        if ((s = take_line(s, e, &out->path)) != NULL && (s = take_line(s, e, &line)) != NULL &&
            sscanf(line, "%lld %lld %lld %lld %lld", &out->when, &out->mtime, &out->size, &y,
                   &x) == 5 && y >= 0 && x >= 0) {
            out->y = (size_t)y;
            out->x = (size_t)x;
            out->hex = strstr(line, " hex") != NULL;
            ok = 1;
            if (text) {
                *n = (size_t)(e - s);
                *text = xmalloc(*n + 1);
                memcpy(*text, s, *n);
                (*text)[*n] = '\0';
            }
        }
    }
    free(line);
    sbuf_free(&b);
    if (!ok) {
        recover_info_free(out);
        return -1;
    }
    return 0;
}

void recover_info_free(RecoverInfo *ri)
{
    free(ri->path);
    ri->path = NULL;
}

void recover_remove(const char *key)
{
    char *p = file_of(key, "txt");

    if (p)
        remove(p);
    free(p);
}

char *recover_orphans(size_t *n)
{
    char *dir = folder(), *v = NULL;
    size_t cap = 0;
    DIR *d;
    struct dirent *de;

    *n = 0;
    if (!dir || (d = opendir(dir)) == NULL) {
        free(dir);
        return NULL;
    }
    while ((de = readdir(d)) != NULL) {
        char key[RECOVER_KEY], *lock;
        intptr_t h;

        if (strlen(de->d_name) != RECOVER_KEY - 1 + 4 || strcmp(de->d_name + 16, ".txt") != 0 ||
            strspn(de->d_name, "0123456789abcdef") != 16)
            continue;
        memcpy(key, de->d_name, 16);
        key[16] = '\0';
        /* one of this xted's: on POSIX opening its lock again would let it go */
        if (find_held(key) >= 0 || (lock = file_of(key, "lock")) == NULL)
            continue;
        h = sys_lock_take(lock);
        free(lock);
        if (h == -1)
            continue;                       /* open in another xted */
        sys_lock_drop(h);
        if (*n == cap) {
            cap = cap ? cap * 2 : 8;
            v = xrealloc(v, cap * RECOVER_KEY);
        }
        memcpy(v + *n * RECOVER_KEY, key, RECOVER_KEY);
        (*n)++;
    }
    closedir(d);
    free(dir);
    return v;
}
