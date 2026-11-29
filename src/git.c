#include "sys.h"
#include "git.h"
#include "shell.h"
#include "i18n.h"
#include "util.h"

#include <errno.h>
#include <limits.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define GIT_TIMEOUT_MS 1500
#define GIT_SLOW_MS 5000           /* blame and show walk the history */
#define GIT_MAX_OUTPUT (8u << 20)

static size_t num(const char *s, size_t n, size_t *i, int *ok)
{
    size_t v = 0, k = 0;

    while (*i < n && s[*i] >= '0' && s[*i] <= '9' && k < 9) {
        v = v * 10 + (size_t)(s[*i] - '0');
        (*i)++;
        k++;
    }
    *ok = k > 0;
    return v;
}

/* "-a[,b] +c[,d] @@" at s[i]; returns 1 and the four numbers. */
static int hunk(const char *s, size_t n, size_t i, size_t *b, size_t *c, size_t *d)
{
    int ok;
    size_t a;

    if (i >= n || s[i] != '-')
        return 0;
    i++;
    a = num(s, n, &i, &ok);
    (void)a;
    if (!ok)
        return 0;
    *b = 1;
    if (i < n && s[i] == ',') {
        i++;
        *b = num(s, n, &i, &ok);
        if (!ok)
            return 0;
    }
    if (i + 1 >= n || s[i] != ' ' || s[i + 1] != '+')
        return 0;
    i += 2;
    *c = num(s, n, &i, &ok);
    if (!ok)
        return 0;
    *d = 1;
    if (i < n && s[i] == ',') {
        i++;
        *d = num(s, n, &i, &ok);
        if (!ok)
            return 0;
    }
    return 1;
}

void git_parse_diff(const char *diff, size_t n, uint8_t *marks, size_t nlines)
{
    size_t pos = 0;

    while (pos < n) {
        size_t len = 0, b, c, d, k;

        while (pos + len < n && diff[pos + len] != '\n')
            len++;
        if (len > 3 && memcmp(diff + pos, "@@ ", 3) == 0 && hunk(diff + pos, len, 3, &b, &c, &d)) {
            if (d == 0) {
                size_t at = c > 0 ? c - 1 : 0;

                if (at < nlines && marks[at] == GIT_NONE)
                    marks[at] = GIT_DEL;
            } else {
                size_t nm = b < d ? b : d;

                for (k = 0; k < d; k++) {
                    size_t at = c - 1 + k;

                    if (c == 0 || at >= nlines)
                        break;
                    marks[at] = k < nm ? GIT_MOD : GIT_ADD;
                }
            }
        }
        pos += len + 1;
    }
}

/* Splits path into its folder and base name: *copy holds both (free it). */
static void split_path(const char *path, char **copy, const char **dir, const char **base)
{
    char *slash;

    *copy = xstrdup(path);
    slash = strrchr(*copy, '/');
    *dir = ".";
    *base = *copy;
    if (slash) {
        *slash = '\0';
        *dir = slash == *copy ? "/" : *copy;
        *base = slash + 1;
    }
}

/* 1 if base is tracked by the repository of dir, 0 if not (or no repository), -1 if git cannot
 * be run. */
static int tracked(const char *dir, const char *base)
{
    const char *ls[] = { "git", "-C", NULL, "ls-files", "--error-unmatch", "--", NULL, NULL };
    int st = 0, r;

    /* reading must not take the index lock behind the user's back */
    sys_setenv("GIT_OPTIONAL_LOCKS", "0");
    ls[2] = dir;
    ls[6] = base;
    r = shell_capture(ls, NULL, NULL, 0, NULL, NULL, GIT_TIMEOUT_MS, 1 << 16, &st);
    if (r != 0 || (WIFEXITED(st) && WEXITSTATUS(st) == 127))
        return -1;
    return WIFEXITED(st) && WEXITSTATUS(st) == 0;
}

/* The first line of what git wrote on stderr, without "fatal: ". */
static void git_error(const SBuf *e, char *err, size_t ecap)
{
    const char *s = e->p ? e->p : "";
    size_t n = 0;

    if (strncmp(s, "fatal: ", 7) == 0 || strncmp(s, "error: ", 7) == 0)
        s += 7;
    while (s[n] && s[n] != '\n' && s[n] != '\r')
        n++;
    snprintf(err, ecap, "%.*s", (int)n, s);
}

int git_file_marks(const char *path, size_t nlines, uint8_t **marks)
{
    char *copy;
    const char *dir, *base;
    const char *diff[] = { "git", "-C", NULL, "-c", "core.quotepath=off", "diff", "--no-color",
                           "--no-ext-diff", "-U0", "HEAD", "--", NULL, NULL };
    SBuf out = SBUF_INIT;
    int st = 0, r, result = 0;

    split_path(path, &copy, &dir, &base);
    r = tracked(dir, base);
    if (r <= 0) {
        result = r;                         /* not tracked, or not a repository */
        goto done;
    }
    diff[2] = dir;
    diff[11] = base;
    r = shell_capture(diff, NULL, NULL, 0, &out, NULL, GIT_TIMEOUT_MS, GIT_MAX_OUTPUT, &st);
    if (r == 0 && WIFEXITED(st) && WEXITSTATUS(st) != 0) {
        /* no commit yet: compare with the index instead */
        const char *idx[] = { "git", "-C", dir, "-c", "core.quotepath=off", "diff", "--no-color",
                              "--no-ext-diff", "-U0", "--", base, NULL };

        out.len = 0;
        r = shell_capture(idx, NULL, NULL, 0, &out, NULL, GIT_TIMEOUT_MS, GIT_MAX_OUTPUT, &st);
    }
    if (r != 0 || !WIFEXITED(st) || WEXITSTATUS(st) != 0) {
        result = -1;
        goto done;
    }
    *marks = xmalloc(nlines ? nlines : 1);
    memset(*marks, 0, nlines ? nlines : 1);
    git_parse_diff(out.p ? out.p : "", out.len, *marks, nlines);
    result = 1;
done:
    sbuf_free(&out);
    free(copy);
    return result;
}

/* ---- blame -------------------------------------------------------------------- */

/* "key value" at l: copies value into dst. */
static int field(const char *l, size_t len, const char *key, char *dst, size_t cap)
{
    size_t k = strlen(key), n;

    if (len < k || memcmp(l, key, k) != 0)
        return 0;
    n = len - k < cap - 1 ? len - k : cap - 1;
    memcpy(dst, l + k, n);
    dst[n] = '\0';
    return 1;
}

int git_parse_blame(const char *s, size_t n, GitBlame *b)
{
    size_t pos = 0, k;
    char v[32];
    int first = 1;

    memset(b, 0, sizeof *b);
    while (pos < n) {
        const char *l = s + pos;
        size_t len = 0;

        while (pos + len < n && s[pos + len] != '\n')
            len++;
        if (first) {
            for (k = 0; k < len && k < 40; k++)
                if (!strchr("0123456789abcdef", l[k]))
                    break;
            if (k != 40)
                return 0;
            memcpy(b->hash, l, 40);
            b->uncommitted = strspn(b->hash, "0") == 40;
            first = 0;
        } else if (len > 0 && l[0] == '\t') {
            break;                          /* the line itself: the header is over */
        } else if (field(l, len, "author-time ", v, sizeof v)) {
            b->time = strtoll(v, NULL, 10);
        } else if (field(l, len, "author-tz ", v, sizeof v)) {
            long z = strtol(v + (v[0] == '+' || v[0] == '-'), NULL, 10);

            b->tz = (int)((z / 100) * 60 + z % 100) * (v[0] == '-' ? -1 : 1);
        } else if (!field(l, len, "author ", b->author, sizeof b->author)) {
            field(l, len, "summary ", b->summary, sizeof b->summary);
        }
        pos += len + 1;
    }
    return !first;
}

void git_blame_date(const GitBlame *b, char *out, size_t cap)
{
    time_t t = (time_t)(b->time + (long long)b->tz * 60);
    struct tm *tm = gmtime(&t);

    if (tm)
        snprintf(out, cap, "%04d-%02d-%02d", tm->tm_year + 1900, tm->tm_mon + 1, tm->tm_mday);
    else
        snprintf(out, cap, "?");
}

int git_blame_line(const char *path, const char *text, size_t n, size_t line, GitBlame *out,
                   char *err, size_t ecap)
{
    char *copy, range[48];
    const char *dir, *base;
    const char *av[] = { "git", "-C", NULL, "blame", "--porcelain", "-L", range, "--contents", "-",
                         "--", NULL, NULL };
    SBuf o = SBUF_INIT, e = SBUF_INIT;
    int st = 0, r;

    split_path(path, &copy, &dir, &base);
    r = tracked(dir, base);
    if (r <= 0)
        goto done;
    snprintf(range, sizeof range, "%zu,%zu", line, line);
    av[2] = dir;
    av[10] = base;
    r = shell_capture(av, NULL, text, n, &o, &e, GIT_SLOW_MS, 1 << 20, &st);
    if (r == -2) {
        snprintf(err, ecap, "%s", tr("git took too long"));
        r = -2;
    } else if (r != 0) {
        r = -1;
    } else if (!WIFEXITED(st) || WEXITSTATUS(st) != 0) {
        git_error(&e, err, ecap);
        r = -2;
    } else if (!git_parse_blame(o.p ? o.p : "", o.len, out)) {
        snprintf(err, ecap, "%s", tr("unexpected output from git blame"));
        r = -2;
    } else {
        r = 1;
    }
done:
    sbuf_free(&o);
    sbuf_free(&e);
    free(copy);
    return r;
}

/* ---- comparison with HEAD ----------------------------------------------------- */

static const char *tmp_dir(void)
{
    const char *v[] = { "TMPDIR", "TEMP", "TMP" };
    size_t i;

    for (i = 0; i < 3; i++)
        if (getenv(v[i]) && getenv(v[i])[0])
            return getenv(v[i]);
    return "/tmp";
}

int git_diff_head(const char *path, const char *text, size_t n, const char *label, SBuf *out,
                  char *err, size_t ecap)
{
    char *copy, spec[PATH_MAX + 16], tmp[PATH_MAX + 32];
    const char *dir, *base, *p, *end;
    const char *show[] = { "git", "-C", NULL, "show", spec, NULL };
    const char *diff[] = { "git", "-C", NULL, "diff", "--no-index", "--no-color", "--no-ext-diff",
                           "-U3", "--", tmp, "-", NULL };
    SBuf head = SBUF_INIT, o = SBUF_INIT, e = SBUF_INIT;
    size_t i, k;
    int st = 0, r, fd = -1, made = 0;

    split_path(path, &copy, &dir, &base);
    r = tracked(dir, base);
    if (r <= 0)
        goto done;
    snprintf(spec, sizeof spec, "HEAD:./%s", base);
    show[2] = diff[2] = dir;
    r = shell_capture(show, NULL, NULL, 0, &head, NULL, GIT_SLOW_MS, GIT_MAX_OUTPUT, &st);
    if (r != 0 || !WIFEXITED(st) || WEXITSTATUS(st) != 0)
        head.len = 0;                       /* not in HEAD yet: every line is new */
    /* the buffer's lines end with LF, whatever the file has on disk */
    for (i = k = 0; i < head.len; i++)
        if (!(head.p[i] == '\r' && i + 1 < head.len && head.p[i + 1] == '\n'))
            head.p[k++] = head.p[i];
    head.len = k;
    snprintf(tmp, sizeof tmp, "%s/xted-head-XXXXXX", tmp_dir());
    fd = mkstemp(tmp);
    made = fd >= 0;
    if (fd < 0 || (head.len > 0 && write(fd, head.p, head.len) != (ssize_t)head.len)) {
        snprintf(err, ecap, "%s: %s", tmp, strerror(errno));
        r = -2;
        goto done;
    }
    close(fd);
    fd = -1;
    r = shell_capture(diff, NULL, text, n, &o, &e, GIT_SLOW_MS, GIT_MAX_OUTPUT, &st);
    if (r == -2) {
        snprintf(err, ecap, "%s", tr("git took too long"));
        goto done;
    }
    if (r != 0) {
        r = -1;
        goto done;
    }
    if (!WIFEXITED(st) || WEXITSTATUS(st) > 1) {
        git_error(&e, err, ecap);
        r = -2;
        goto done;
    }
    r = 1;
    out->len = 0;
    if (WEXITSTATUS(st) == 0)
        goto done;                          /* the same text */
    /* git's header names the temporary files: ours names the file */
    p = o.p ? o.p : "";
    end = p + o.len;
    while (p < end && !(end - p > 3 && memcmp(p, "@@ ", 3) == 0 && (p == o.p || p[-1] == '\n')))
        p++;
    if (p >= end) {
        snprintf(err, ecap, "%s", tr("the file is not text"));
        r = -2;
        goto done;
    }
    sbuf_adds(out, "--- ");
    sbuf_adds(out, label);
    sbuf_adds(out, " (HEAD)\n+++ ");
    sbuf_adds(out, label);
    sbuf_adds(out, "\n");
    sbuf_add(out, p, (size_t)(end - p));
done:
    if (fd >= 0)
        close(fd);
    if (made)
        remove(tmp);
    sbuf_free(&head);
    sbuf_free(&o);
    sbuf_free(&e);
    free(copy);
    return r;
}

long git_diff_line(const char *text, size_t n, size_t y)
{
    size_t pos = 0, i = 0, b, c, d;
    long next = -1;                         /* the file's line (1-based) of the next ' ' or '+' */

    while (pos <= n) {
        const char *l = text + pos;
        size_t len = 0;
        int head;

        while (pos + len < n && text[pos + len] != '\n')
            len++;
        head = len > 3 && memcmp(l, "@@ ", 3) == 0 && hunk(l, len, 3, &b, &c, &d);
        if (head)
            next = (long)c;                 /* "+c,0": removed after line c, its mark */
        if (i == y) {
            if (next < 0)
                return -1;
            if (len > 0 && l[0] == '\\')
                next--;                     /* "\ No newline at end of file" */
            return next > 1 ? next - 1 : 0;
        }
        if (!head && next >= 0 && (len == 0 || l[0] == ' ' || l[0] == '+'))
            next++;
        pos += len + 1;
        i++;
    }
    return -1;
}
