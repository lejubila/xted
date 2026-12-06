#include "hex.h"
#include "buffer.h"
#include "i18n.h"
#include "sys.h"
#include "util.h"

#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define HEX_WIN ((size_t)256 << 10)     /* what a big file reads at a time */

void hex_init(HexBuf *h)
{
    memset(h, 0, sizeof *h);
    h->fd = -1;
}

static void op_free(HexOp *o)
{
    free(o->old);
    free(o->new_);
}

void hex_free(HexBuf *h)
{
    size_t i;

    for (i = 0; i < h->nops; i++)
        op_free(&h->ops[i]);
    free(h->ops);
    free(h->p);
    free(h->win);
    free(h->marks);
    if (h->fd >= 0)
        close(h->fd);
    hex_init(h);
}

size_t hex_size(const HexBuf *h)
{
    return h->big ? h->size : h->cap - (h->gap1 - h->gap0);
}

int hex_load(HexBuf *h, const char *path, size_t limit, char *err, size_t errlen)
{
    int fd = open(path, O_RDONLY);
    struct stat st;
    long long sz;
    size_t n, got = 0;

    hex_free(h);
    if (fd < 0) {
        snprintf(err, errlen, "%s", strerror(errno));
        return -1;
    }
    if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode) || (sz = sys_fsize(fd)) < 0) {
        snprintf(err, errlen, "%s", S_ISDIR(st.st_mode) ? tr("is a directory")
                                                        : tr("is not a regular file"));
        close(fd);
        return -1;
    }
    if ((unsigned long long)sz > SIZE_MAX / 2) {
        snprintf(err, errlen, "%s", tr("the file is too large"));
        close(fd);
        return -1;
    }
    n = (size_t)sz;
    if (n > limit) {
        h->big = 1;
        h->fd = fd;
        h->size = n;
        return 0;
    }
    h->cap = n + 4096;
    h->p = xmalloc(h->cap);
    while (got < n) {
        long r = sys_pread(fd, h->p + got, n - got, (long long)got);

        if (r < 0 && errno == EINTR)
            continue;
        if (r <= 0)
            break;
        got += (size_t)r;
    }
    close(fd);
    if (got < n) {
        snprintf(err, errlen, "%s", strerror(errno ? errno : EIO));
        hex_free(h);
        return -1;
    }
    h->gap0 = n;
    h->gap1 = h->cap;
    return 0;
}

int hex_load_fd(HexBuf *h, int fd, size_t limit, char *err, size_t errlen)
{
    size_t got = 0;

    hex_free(h);
    h->cap = 65536;
    h->p = xmalloc(h->cap);
    for (;;) {
        ssize_t r;

        if (got == h->cap) {
            if (h->cap > limit) {
                snprintf(err, errlen, "%s", tr("the file is too large"));
                hex_free(h);
                return -1;
            }
            h->cap *= 2;
            h->p = xrealloc(h->p, h->cap);
        }
        r = read(fd, h->p + got, h->cap - got);
        if (r < 0 && errno == EINTR)
            continue;
        if (r < 0) {
            snprintf(err, errlen, "%s", strerror(errno));
            hex_free(h);
            return -1;
        }
        if (r == 0)
            break;
        got += (size_t)r;
    }
    h->gap0 = got;
    h->gap1 = h->cap;
    return 0;
}

static long emit_hex(int fd, void *ctx, char *err, size_t errlen)
{
    HexBuf *h = ctx;
    const unsigned char *part[2];
    size_t len[2], i;

    part[0] = h->p;
    len[0] = h->gap0;
    part[1] = h->p + h->gap1;
    len[1] = h->cap - h->gap1;
    for (i = 0; i < 2; i++) {
        const unsigned char *s = part[i];
        size_t n = len[i];

        while (n > 0) {
            ssize_t w = write(fd, s, n);

            if (w < 0 && errno == EINTR)
                continue;
            if (w < 0) {
                snprintf(err, errlen, "%s", strerror(errno));
                return -1;
            }
            s += w;
            n -= (size_t)w;
        }
    }
    return (long)hex_size(h);
}

long hex_save(HexBuf *h, const char *path, char *err, size_t errlen)
{
    long n;

    if (h->big) {
        snprintf(err, errlen, "%s", tr("the file is too large to change"));
        return -1;
    }
    n = buf_write_file(path, emit_hex, h, err, errlen);
    if (n < 0)
        return -1;
    h->saved_at = h->cur;
    h->open = 0;
    h->gen++;
    return n;
}

/* Moves the gap to off, with room for at least need bytes. */
static void gap_at(HexBuf *h, size_t off, size_t need)
{
    if (h->gap1 - h->gap0 < need) {
        size_t tail = h->cap - h->gap1, ncap = h->cap + need + h->cap / 2 + 4096;

        h->p = xrealloc(h->p, ncap);
        memmove(h->p + ncap - tail, h->p + h->gap1, tail);
        h->gap1 = ncap - tail;
        h->cap = ncap;
    }
    if (off < h->gap0) {
        size_t n = h->gap0 - off;

        memmove(h->p + h->gap1 - n, h->p + off, n);
        h->gap0 -= n;
        h->gap1 -= n;
    } else if (off > h->gap0) {
        size_t n = off - h->gap0;

        memmove(h->p + h->gap0, h->p + h->gap1, n);
        h->gap0 += n;
        h->gap1 += n;
    }
}

int hex_get(HexBuf *h, size_t off)
{
    if (off >= hex_size(h))
        return -1;
    if (h->big) {
        if (!h->win || off < h->win_off || off >= h->win_off + h->win_len) {
            long r;

            if (!h->win)
                h->win = xmalloc(HEX_WIN);
            h->win_off = off - off % HEX_WIN;
            r = sys_pread(h->fd, h->win, HEX_WIN, (long long)h->win_off);
            h->win_len = r > 0 ? (size_t)r : 0;
            if (off >= h->win_off + h->win_len)
                return -1;
        }
        return h->win[off - h->win_off];
    }
    return off < h->gap0 ? h->p[off] : h->p[off + (h->gap1 - h->gap0)];
}

size_t hex_read(HexBuf *h, size_t off, unsigned char *out, size_t n)
{
    size_t i;

    for (i = 0; i < n; i++) {
        int c = hex_get(h, off + i);

        if (c < 0)
            break;
        out[i] = (unsigned char)c;
    }
    return i;
}

static unsigned char *dup_bytes(const unsigned char *s, size_t n)
{
    unsigned char *d = xmalloc(n ? n : 1);

    if (n)
        memcpy(d, s, n);
    return d;
}

/* The bytes change, without recording. */
static void raw_replace(HexBuf *h, size_t off, size_t ndel, const unsigned char *ins, size_t nins)
{
    gap_at(h, off, nins);
    h->gap1 += ndel;
    if (nins)
        memcpy(h->p + h->gap0, ins, nins);
    h->gap0 += nins;
    h->gen++;
}

int hex_replace(HexBuf *h, size_t off, size_t ndel, const unsigned char *ins, size_t nins)
{
    size_t size = hex_size(h), i;
    HexOp *o;

    if (h->big || off > size)
        return -1;
    if (ndel > size - off)
        ndel = size - off;
    if (ndel == 0 && nins == 0)
        return 0;
    for (i = h->cur; i < h->nops; i++)
        op_free(&h->ops[i]);
    h->nops = h->cur;
    if (h->saved_at > h->cur)
        h->saved_at = (size_t)-1;           /* the saved state cannot come back */
    if (!h->open)
        h->group++;
    if (h->nops == h->opcap) {
        h->opcap = h->opcap ? h->opcap * 2 : 64;
        h->ops = xrealloc(h->ops, h->opcap * sizeof *h->ops);
    }
    o = &h->ops[h->nops++];
    o->off = off;
    o->nold = ndel;
    o->old = xmalloc(ndel ? ndel : 1);
    hex_read(h, off, o->old, ndel);
    o->nnew = nins;
    o->new_ = dup_bytes(ins, nins);
    o->group = h->group;
    h->cur = h->nops;
    h->open = 1;
    raw_replace(h, off, ndel, ins, nins);
    return 0;
}

void hex_close(HexBuf *h)
{
    h->open = 0;
}

int hex_undo(HexBuf *h, size_t *off)
{
    unsigned g;

    if (h->cur == 0)
        return 0;
    g = h->ops[h->cur - 1].group;
    while (h->cur > 0 && h->ops[h->cur - 1].group == g) {
        HexOp *o = &h->ops[--h->cur];

        raw_replace(h, o->off, o->nnew, o->old, o->nold);
        *off = o->off;
    }
    h->open = 0;
    return 1;
}

int hex_redo(HexBuf *h, size_t *off)
{
    unsigned g;

    if (h->cur == h->nops)
        return 0;
    g = h->ops[h->cur].group;
    while (h->cur < h->nops && h->ops[h->cur].group == g) {
        HexOp *o = &h->ops[h->cur++];

        raw_replace(h, o->off, o->nold, o->new_, o->nnew);
        *off = o->off + o->nnew;
    }
    h->open = 0;
    return 1;
}

int hex_dirty(const HexBuf *h)
{
    return h->cur != h->saved_at;
}

/* The marks follow a change: ndel bytes at off became nins, which are marked. */
static void marks_apply(HexBuf *h, size_t off, size_t ndel, size_t nins)
{
    size_t i, k = 0, end = off + ndel;

    for (i = 0; i < h->nmarks; i++) {
        size_t a = h->marks[i][0], b = h->marks[i][1];

        /* what was deleted goes, what follows moves */
        if (a >= end) {
            a = a - ndel + nins;
            b = b - ndel + nins;
        } else if (b > off) {
            size_t na = a < off ? a : off, nb = b > end ? b - ndel + nins : off;

            a = na;
            b = nb > na ? nb : na;
        }
        if (b > a) {
            h->marks[k][0] = a;
            h->marks[k++][1] = b;
        }
    }
    h->nmarks = k;
    if (nins == 0)
        return;
    h->marks = xrealloc(h->marks, (h->nmarks + 1) * sizeof *h->marks);
    h->marks[h->nmarks][0] = off;
    h->marks[h->nmarks++][1] = off + nins;
}

static int cmp_range(const void *a, const void *b)
{
    const size_t *x = a, *y = b;

    return x[0] < y[0] ? -1 : x[0] > y[0];
}

int hex_changed(HexBuf *h, size_t off)
{
    size_t lo = 0, hi;

    if (h->marks_gen != h->gen || !h->marks) {
        size_t i, k = 0;

        h->nmarks = 0;
        h->marks_gen = h->gen;
        if (h->saved_at == (size_t)-1 || h->saved_at <= h->cur) {
            for (i = h->saved_at == (size_t)-1 ? 0 : h->saved_at; i < h->cur; i++)
                marks_apply(h, h->ops[i].off, h->ops[i].nold, h->ops[i].nnew);
        } else {
            for (i = h->saved_at; i > h->cur; i--)
                marks_apply(h, h->ops[i - 1].off, h->ops[i - 1].nnew, h->ops[i - 1].nold);
        }
        if (!h->marks)
            h->marks = xmalloc(sizeof *h->marks);
        /* sorted and merged, for the search below */
        qsort(h->marks, h->nmarks, sizeof *h->marks, cmp_range);
        for (i = 0; i < h->nmarks; i++) {
            if (k > 0 && h->marks[i][0] <= h->marks[k - 1][1]) {
                if (h->marks[i][1] > h->marks[k - 1][1])
                    h->marks[k - 1][1] = h->marks[i][1];
            } else {
                h->marks[k][0] = h->marks[i][0];
                h->marks[k++][1] = h->marks[i][1];
            }
        }
        h->nmarks = k;
    }
    hi = h->nmarks;
    while (lo < hi) {
        size_t mid = (lo + hi) / 2;

        if (h->marks[mid][1] <= off)
            lo = mid + 1;
        else
            hi = mid;
    }
    return lo < h->nmarks && h->marks[lo][0] <= off;
}

static int hexval(int c)
{
    if (c >= '0' && c <= '9')
        return c - '0';
    c = tolower(c);
    return c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
}

int hex_is_hex(const char *s, size_t n)
{
    size_t i, digits = 0;

    for (i = 0; i < n; i++) {
        if (s[i] == '0' && i + 1 < n && (s[i + 1] == 'x' || s[i + 1] == 'X') &&
            (i == 0 || s[i - 1] == ' ')) {
            i++;
            continue;
        }
        if (s[i] == ' ' || s[i] == '\t') {
            if (digits % 2)
                return 0;               /* a byte is two digits */
            continue;
        }
        if (hexval((unsigned char)s[i]) < 0)
            return 0;
        digits++;
    }
    return digits > 0 && digits % 2 == 0;
}

size_t hex_parse(const char *s, unsigned char *out, size_t cap, int *was_hex)
{
    size_t n = strlen(s), k = 0, i;

    *was_hex = 0;
    if (n >= 1 && s[0] == '"') {
        s++;
        n--;
        if (n > 0 && s[n - 1] == '"')
            n--;
    } else if (hex_is_hex(s, n)) {
        int hi = -1;

        *was_hex = 1;
        for (i = 0; i < n && k < cap; i++) {
            int v;

            if (s[i] == '0' && i + 1 < n && (s[i + 1] == 'x' || s[i + 1] == 'X') &&
                (i == 0 || s[i - 1] == ' ')) {
                i++;
                continue;
            }
            if ((v = hexval((unsigned char)s[i])) < 0)
                continue;
            if (hi < 0) {
                hi = v;
            } else {
                out[k++] = (unsigned char)(hi << 4 | v);
                hi = -1;
            }
        }
        return k;
    }
    for (i = 0; i < n && k < cap; i++)
        out[k++] = (unsigned char)s[i];
    return k;
}

static int match_at(HexBuf *h, size_t at, const unsigned char *pat, size_t n)
{
    size_t i;

    for (i = 0; i < n; i++)
        if (hex_get(h, at + i) != pat[i])
            return 0;
    return 1;
}

int hex_find(HexBuf *h, const unsigned char *pat, size_t n, size_t from, int back, size_t *at)
{
    size_t size = hex_size(h), last, i, k;

    if (n == 0 || n > size)
        return 0;
    last = size - n;
    if (from > last)
        from = back ? last : 0;
    /* at most every position once, from "from" round the end */
    for (k = 0, i = from; k <= last; k++) {
        if (hex_get(h, i) == pat[0] && match_at(h, i, pat, n)) {
            *at = i;
            return 1;
        }
        if (back)
            i = i == 0 ? last : i - 1;
        else
            i = i == last ? 0 : i + 1;
    }
    return 0;
}
