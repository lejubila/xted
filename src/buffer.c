#include "sys.h"
#include "buffer.h"
#include "i18n.h"
#include "utf8.h"
#include "util.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

#define FLUSH_AT 65536

static void line_reserve(Line *l, size_t need)
{
    size_t nc;

    if (need <= l->cap)
        return;
    nc = l->cap * 2;
    if (nc < need)
        nc = need;
    if (nc < 16)
        nc = 16;
    l->s = xrealloc(l->s, nc);
    l->cap = nc;
}

static void lines_reserve(Buffer *b, size_t need)
{
    size_t nc;

    if (need <= b->cap)
        return;
    nc = b->cap * 2;
    if (nc < need)
        nc = need;
    b->lines = xrealloc(b->lines, nc * sizeof(Line));
    b->cap = nc;
}

static void lines_clear(Buffer *b)
{
    size_t i;

    for (i = 0; i < b->nlines; i++)
        free(b->lines[i].s);
    b->nlines = 0;
    b->stable = 0;
    b->gen++;
}

static void push_line(Buffer *b, const char *s, size_t n)
{
    Line *l;

    lines_reserve(b, b->nlines + 1);
    l = &b->lines[b->nlines++];
    l->len = l->cap = n;
    l->s = NULL;
    l->hl = 0;
    l->git = 0;
    l->fold = 0;
    if (n > 0) {
        l->s = xmalloc(n);
        memcpy(l->s, s, n);
    }
}

void buf_init(Buffer *b)
{
    memset(b, 0, sizeof *b);
    push_line(b, NULL, 0);
    b->final_newline = 1;
    b->empty_origin = 1;
}

const char *buf_enc_name(int enc)
{
    static const char *const names[ENC_COUNT] = {
        "UTF-8", "UTF-8 BOM", "UTF-16 LE", "UTF-16 BE", "Windows-1252", "ISO-8859-1",
    };

    return enc >= 0 && enc < ENC_COUNT ? names[enc] : "UTF-8";
}

int buf_enc_parse(const char *name)
{
    static const char *const names[ENC_COUNT] = {
        "utf-8", "utf-8-bom", "utf-16le", "utf-16be", "windows-1252", "latin1",
    };
    int i;

    for (i = 0; i < ENC_COUNT; i++)
        if (strcasecmp(name, names[i]) == 0)
            return i;
    return ENC_AUTO;
}

/* Windows-1252 from 0x80 to 0x9F; the five bytes it leaves out are the C1 control of the same
 * value, as in Latin-1, so that every byte comes and goes unchanged. */
static const uint16_t cp1252[32] = {
    0x20AC, 0x81, 0x201A, 0x0192, 0x201E, 0x2026, 0x2020, 0x2021,
    0x02C6, 0x2030, 0x0160, 0x2039, 0x0152, 0x8D, 0x017D, 0x8F,
    0x90, 0x2018, 0x2019, 0x201C, 0x201D, 0x2022, 0x2013, 0x2014,
    0x02DC, 0x2122, 0x0161, 0x203A, 0x0153, 0x9D, 0x017E, 0x0178,
};

/* The byte of cp in a single-byte encoding, or -1 if it has none. */
static int single_byte(int enc, uint32_t cp)
{
    int i;

    if (cp < 0x80 || (cp >= 0xA0 && cp <= 0xFF))
        return (int)cp;
    if (enc == ENC_LATIN1)
        return cp <= 0xFF ? (int)cp : -1;
    for (i = 0; i < 32; i++)
        if (cp1252[i] == cp)
            return 0x80 + i;
    return -1;
}

static int is_single(int enc)
{
    return enc == ENC_CP1252 || enc == ENC_LATIN1;
}

int buf_enc_check(const Buffer *b, size_t *y, size_t *x)
{
    size_t i, j;

    if (!is_single(b->enc))
        return 1;
    for (i = 0; i < b->nlines; i++) {
        const Line *l = &b->lines[i];

        for (j = 0; j < l->len;) {
            uint32_t c;
            int n = utf8_decode(l->s + j, l->len - j, &c);

            if (single_byte(b->enc, c) < 0) {
                *y = i;
                *x = j;
                return 0;
            }
            j += (size_t)n;
        }
    }
    return 1;
}

static int bom_of(const unsigned char *s, size_t n, size_t *skip)
{
    if (n >= 3 && s[0] == 0xEF && s[1] == 0xBB && s[2] == 0xBF) {
        *skip = 3;
        return ENC_UTF8_BOM;
    }
    if (n >= 2 && ((s[0] == 0xFF && s[1] == 0xFE) || (s[0] == 0xFE && s[1] == 0xFF))) {
        *skip = 2;
        return s[0] == 0xFE ? ENC_UTF16BE : ENC_UTF16LE;
    }
    *skip = 0;
    return ENC_AUTO;
}

static int utf8_valid(const unsigned char *s, size_t n)
{
    size_t i = 0;

    while (i < n) {
        uint32_t c;
        int k;

        if (s[i] < 0x80) {
            i++;
            continue;
        }
        k = utf8_decode((const char *)s + i, n - i, &c);
        if (c == 0xFFFD && !(n - i >= 3 && s[i] == 0xEF && s[i + 1] == 0xBF && s[i + 2] == 0xBD))
            return 0;
        i += (size_t)k;
    }
    return 1;
}

/* data[skip, len) as UTF-16 replaced by its UTF-8; -1 (data untouched) if it is not valid: an odd
 * length, half a surrogate pair. */
static int utf16_decode(char **data, size_t *len, size_t skip, int be)
{
    const unsigned char *s = (const unsigned char *)*data;
    size_t n = *len, i;
    SBuf o = SBUF_INIT;

    if ((n - skip) % 2)
        return -1;
    for (i = skip; i < n; i += 2) {
        uint32_t c = be ? (uint32_t)(s[i] << 8 | s[i + 1]) : (uint32_t)(s[i + 1] << 8 | s[i]);
        char u[4];

        if (c >= 0xD800 && c <= 0xDBFF && i + 3 < n) {
            uint32_t lo = be ? (uint32_t)(s[i + 2] << 8 | s[i + 3])
                             : (uint32_t)(s[i + 3] << 8 | s[i + 2]);

            if (lo < 0xDC00 || lo > 0xDFFF)
                goto bad;
            c = 0x10000 + ((c - 0xD800) << 10) + (lo - 0xDC00);
            i += 2;
        } else if (c >= 0xD800 && c <= 0xDFFF) {
            goto bad;
        }
        sbuf_add(&o, u, (size_t)utf8_encode(c, u));
    }
    free(*data);
    *len = o.len;
    *data = o.p ? o.p : xstrdup("");
    return 0;
bad:
    sbuf_free(&o);
    return -1;
}

static void single_decode(char **data, size_t *len, int enc)
{
    const unsigned char *s = (const unsigned char *)*data;
    size_t n = *len, i;
    SBuf o = SBUF_INIT;

    for (i = 0; i < n; i++) {
        uint32_t c = s[i];
        char u[4];

        if (enc == ENC_CP1252 && c >= 0x80 && c < 0xA0)
            c = cp1252[c - 0x80];
        sbuf_add(&o, u, (size_t)utf8_encode(c, u));
    }
    free(*data);
    *len = o.len;
    *data = o.p ? o.p : xstrdup("");
}

/* The text of a file as UTF-8, *data and *len replaced; returns its encoding (see buf_load_as).
 * A UTF-16 that is not valid is left as it is, as UTF-8: shown and saved back byte for byte. */
static int decode(char **data, size_t *len, int want, int force)
{
    size_t skip;
    int bom = bom_of((const unsigned char *)*data, *len, &skip), enc;

    if (force) {
        enc = want;
        if (!(bom == enc || (bom == ENC_UTF8_BOM && enc == ENC_UTF8)))
            skip = 0;
    } else if (bom != ENC_AUTO) {
        enc = bom;
    } else if (want != ENC_AUTO) {
        enc = want;
    } else {
        enc = utf8_valid((const unsigned char *)*data, *len) ? ENC_UTF8 : ENC_CP1252;
    }
    if (enc == ENC_UTF16LE || enc == ENC_UTF16BE) {
        if (utf16_decode(data, len, skip, enc == ENC_UTF16BE) < 0)
            return ENC_UTF8;
    } else if (is_single(enc)) {
        single_decode(data, len, enc);
    } else if (skip) {
        memmove(*data, *data + skip, *len - skip);
        *len -= skip;
    }
    return enc;
}

/* What buf_save writes, in the encoding of the file: s[0, n) (whole lines) appended to out. A
 * character the encoding has not (buf_enc_check tells it first) is written as '?'. */
static void encode(int enc, const char *s, size_t n, SBuf *out)
{
    size_t i = 0;

    if (enc != ENC_UTF16LE && enc != ENC_UTF16BE && !is_single(enc)) {
        sbuf_add(out, s, n);
        return;
    }
    while (i < n) {
        uint32_t c;
        unsigned w[2];
        int k, nw = 1;

        i += (size_t)utf8_decode(s + i, n - i, &c);
        if (is_single(enc)) {
            int b = single_byte(enc, c);
            char ch = (char)(b < 0 ? '?' : b);

            sbuf_add(out, &ch, 1);
            continue;
        }
        if (c >= 0x10000) {
            w[0] = 0xD800 + ((c - 0x10000) >> 10);
            w[1] = 0xDC00 + ((c - 0x10000) & 0x3FF);
            nw = 2;
        } else {
            w[0] = c;
        }
        for (k = 0; k < nw; k++) {
            char b[2];

            b[enc == ENC_UTF16BE ? 0 : 1] = (char)(w[k] >> 8);
            b[enc == ENC_UTF16BE ? 1 : 0] = (char)(w[k] & 0xFF);
            sbuf_add(out, b, 2);
        }
    }
}

void buf_free(Buffer *b)
{
    lines_clear(b);
    free(b->lines);
    free(b->path);
    undo_free(&b->undo);
    memset(b, 0, sizeof *b);
}

static int read_all(int fd, size_t hint, char **out, size_t *outlen)
{
    size_t cap = hint + 1, len = 0;
    char *p = xmalloc(cap);

    for (;;) {
        ssize_t n;

        if (len == cap) {
            cap *= 2;
            p = xrealloc(p, cap);
        }
        n = read(fd, p + len, cap - len);
        if (n < 0) {
            if (errno == EINTR)
                continue;
            free(p);
            return -1;
        }
        if (n == 0)
            break;
        len += (size_t)n;
    }
    *out = p;
    *outlen = len;
    return 0;
}

/* Replaces the contents with the bytes read from fd, which stays open. */
static void load_data(Buffer *b, char *data, size_t len, int enc, int force);

static int load_fd(Buffer *b, int fd, int enc, int force, char *err, size_t errlen)
{
    struct stat st;
    char *data;
    size_t len;

    if (fstat(fd, &st) < 0) {
        snprintf(err, errlen, "%s", strerror(errno));
        return -1;
    }
    if (read_all(fd, S_ISREG(st.st_mode) ? (size_t)st.st_size : 0, &data, &len) < 0) {
        snprintf(err, errlen, "%s", strerror(errno));
        return -1;
    }
    load_data(b, data, len, enc, force);
    return 0;
}

int buf_load_mem(Buffer *b, const char *p, size_t n)
{
    char *data = xmalloc(n + 1);

    memcpy(data, p, n);
    load_data(b, data, n, ENC_AUTO, 0);
    return 0;
}

/* The lines of data (malloc'd, taken), decoded from enc. */
static void load_data(Buffer *b, char *data, size_t len, int enc, int force)
{
    size_t nl_count = 0;
    const char *p, *end, *first_nl;

    lines_clear(b);
    undo_free(&b->undo);
    b->enc = decode(&data, &len, enc, force);
    b->has_nul = len > 0 && memchr(data, 0, len) != NULL;
    first_nl = memchr(data, '\n', len);
    b->crlf = first_nl && first_nl > data && first_nl[-1] == '\r';
    b->final_newline = 1;
    b->empty_origin = len == 0;

    for (p = data, end = data + len; (p = memchr(p, '\n', (size_t)(end - p))); p++)
        nl_count++;
    lines_reserve(b, nl_count + 1);

    p = data;
    end = data + len;
    while (p < end) {
        const char *nl = memchr(p, '\n', (size_t)(end - p));
        size_t n = (size_t)((nl ? nl : end) - p);

        if (nl && b->crlf && n > 0 && p[n - 1] == '\r')
            n--;
        push_line(b, p, n);
        if (!nl) {
            b->final_newline = 0;
            break;
        }
        p = nl + 1;
    }
    if (b->nlines == 0)
        push_line(b, NULL, 0);
    free(data);

    free(b->path);
    b->path = NULL;
    b->modified = 0;
    b->is_new = 0;
}

int buf_load_fd(Buffer *b, int fd, char *err, size_t errlen)
{
    return load_fd(b, fd, ENC_AUTO, 0, err, errlen);
}

int buf_load(Buffer *b, const char *path, char *err, size_t errlen)
{
    return buf_load_as(b, path, ENC_AUTO, 0, err, errlen);
}

int buf_load_as(Buffer *b, const char *path, int enc, int force, char *err, size_t errlen)
{
    int fd, r;
    struct stat st;

    fd = open(path, O_RDONLY);
    if (fd < 0) {
        if (errno == ENOENT) {
            free(b->path);
            b->path = xstrdup(path);
            b->is_new = 1;
            b->enc = enc == ENC_AUTO ? ENC_UTF8 : enc;
            return 0;
        }
        snprintf(err, errlen, "%s", strerror(errno));
        return -1;
    }
    if (fstat(fd, &st) < 0) {
        snprintf(err, errlen, "%s", strerror(errno));
        close(fd);
        return -1;
    }
    if (!S_ISREG(st.st_mode)) {
        snprintf(err, errlen, "%s", S_ISDIR(st.st_mode) ? tr("is a directory")
                                                        : tr("is not a regular file"));
        close(fd);
        return -1;
    }
    r = load_fd(b, fd, enc, force, err, errlen);
    close(fd);
    if (r < 0)
        return -1;
    b->path = xstrdup(path);
    return 0;
}

static int write_all(int fd, const char *s, size_t n)
{
    while (n > 0) {
        ssize_t w = write(fd, s, n);

        if (w < 0) {
            if (errno == EINTR)
                continue;
            return -1;
        }
        s += w;
        n -= (size_t)w;
    }
    return 0;
}

long buf_write_file(const char *want, long (*emit)(int fd, void *ctx, char *err, size_t errlen),
                    void *ctx, char *err, size_t errlen)
{
    char *real, *tmp = NULL;
    const char *target, *slash;
    size_t dlen;
    struct stat st;
    mode_t mode;
    int fd = -1, existed;
    long total;

    if (!want) {
        snprintf(err, errlen, tr("no file name"));
        return -1;
    }
    real = sys_realpath(want, NULL);
    target = real ? real : want;

    existed = stat(target, &st) == 0;
    if (existed && access(target, W_OK) != 0) {
        snprintf(err, errlen, "%s", strerror(errno));
        goto fail;
    }
    if (existed) {
        mode = st.st_mode & 07777;
    } else {
        mode_t um = umask(0);

        umask(um);
        mode = 0666 & ~um;
    }

    /* temp file next to the target so that rename() stays on one filesystem */
    slash = strrchr(target, '/');
    dlen = slash ? (size_t)(slash - target) + 1 : 0;
    tmp = xmalloc(dlen + 16);
    memcpy(tmp, target, dlen);
    strcpy(tmp + dlen, ".xted.XXXXXX");
    fd = mkstemp(tmp);
    if (fd < 0) {
        snprintf(err, errlen, "%s", strerror(errno));
        free(tmp);
        tmp = NULL;
        goto fail;
    }
    if ((total = emit(fd, ctx, err, errlen)) < 0)
        goto fail;
    if (existed && sys_fchown(fd, st.st_uid, st.st_gid) < 0) {
        /* best effort: not fatal when we are not the owner */
    }
    if (sys_fchmod(fd, mode) < 0 || sys_fsync(fd) < 0) {
        snprintf(err, errlen, "%s", strerror(errno));
        goto fail;
    }
    if (close(fd) < 0) {
        fd = -1;
        snprintf(err, errlen, "%s", strerror(errno));
        goto fail;
    }
    fd = -1;
    if (sys_rename(tmp, target) < 0) {
        snprintf(err, errlen, "%s", strerror(errno));
        goto fail;
    }
    free(tmp);
    free(real);
    return total;

fail:
    if (fd >= 0)
        close(fd);
    if (tmp) {
        unlink(tmp);
        free(tmp);
    }
    free(real);
    return -1;
}

/* The text of a Buffer into fd: the BOM, the lines, in its encoding. */
static long emit_buf(int fd, void *ctx, char *err, size_t errlen)
{
    const Buffer *b = ctx;
    SBuf out = SBUF_INIT, enc_out = SBUF_INIT;
    const char *eol = b->crlf ? "\r\n" : "\n";
    size_t eollen = b->crlf ? 2 : 1, i;
    long total = 0;

    /* the BOM of the file's encoding first */
    if (b->enc >= ENC_UTF8_BOM && b->enc <= ENC_UTF16BE) {
        static const char *const bom[] = { "", "\xEF\xBB\xBF", "\xFF\xFE", "\xFE\xFF" };
        size_t bl = b->enc == ENC_UTF8_BOM ? 3 : 2;

        if (write_all(fd, bom[b->enc], bl) < 0)
            goto fail;
        total += (long)bl;
    }
    for (i = 0; i < b->nlines; i++) {
        int last = i + 1 == b->nlines;

        sbuf_add(&out, b->lines[i].s, b->lines[i].len);
        /* a lone empty line is "\n" in a file that had one, nothing in an empty file */
        if (!last || (b->final_newline && !(b->empty_origin && b->nlines == 1 &&
                                            b->lines[0].len == 0)))
            sbuf_add(&out, eol, eollen);
        if (out.len >= FLUSH_AT || last) {
            const char *w = out.p;
            size_t wl = out.len;

            if (b->enc >= ENC_UTF16LE) {
                enc_out.len = 0;
                encode(b->enc, out.p, out.len, &enc_out);
                w = enc_out.p;
                wl = enc_out.len;
            }
            if (wl > 0 && write_all(fd, w, wl) < 0)
                goto fail;
            total += (long)wl;
            out.len = 0;
        }
    }
    sbuf_free(&out);
    sbuf_free(&enc_out);
    return total;

fail:
    snprintf(err, errlen, "%s", strerror(errno));
    sbuf_free(&out);
    sbuf_free(&enc_out);
    return -1;
}

long buf_save(Buffer *b, const char *path, char *err, size_t errlen)
{
    long total = buf_write_file(path ? path : b->path, emit_buf, b, err, errlen);

    if (total < 0)
        return -1;
    if (path) {
        char *np = xstrdup(path);

        free(b->path);
        b->path = np;
    }
    b->modified = 0;
    b->is_new = 0;
    undo_close(&b->undo);
    b->undo.saved_at = b->undo.cur;
    return total;
}

/* Raw mutations: no undo recording. */

static void touch(Buffer *b, size_t y)
{
    if (b->stable > y)
        b->stable = y;
    b->gen++;
    b->modified = 1;
}

static void raw_insert(Buffer *b, size_t y, size_t x, const char *s, size_t n)
{
    Line *l = &b->lines[y];

    line_reserve(l, l->len + n);
    memmove(l->s + x + n, l->s + x, l->len - x);
    memcpy(l->s + x, s, n);
    l->len += n;
    touch(b, y);
}

static void raw_delete(Buffer *b, size_t y, size_t x, size_t n)
{
    Line *l = &b->lines[y];

    memmove(l->s + x, l->s + x + n, l->len - x - n);
    l->len -= n;
    touch(b, y);
}

static void raw_split(Buffer *b, size_t y, size_t x)
{
    Line *l, *nl;
    size_t tail;

    lines_reserve(b, b->nlines + 1);
    memmove(&b->lines[y + 2], &b->lines[y + 1], (b->nlines - y - 1) * sizeof(Line));
    b->nlines++;
    l = &b->lines[y];
    nl = &b->lines[y + 1];
    tail = l->len - x;
    nl->s = NULL;
    nl->hl = 0;
    nl->git = 0;
    nl->fold = 0;
    nl->len = nl->cap = tail;
    if (tail > 0) {
        nl->s = xmalloc(tail);
        memcpy(nl->s, l->s + x, tail);
    }
    l->len = x;
    touch(b, y);
}

static void raw_join(Buffer *b, size_t y)
{
    Line *l = &b->lines[y], *next = &b->lines[y + 1];

    if (next->len > 0) {
        line_reserve(l, l->len + next->len);
        memcpy(l->s + l->len, next->s, next->len);
        l->len += next->len;
    }
    if (l->fold == 0)
        l->fold = next->fold;
    free(next->s);
    memmove(next, next + 1, (b->nlines - y - 2) * sizeof(Line));
    b->nlines--;
    touch(b, y);
}

void buf_insert(Buffer *b, size_t y, size_t x, const char *s, size_t n)
{
    if (n == 0)
        return;
    raw_insert(b, y, x, s, n);
    undo_record(&b->undo, OP_INSERT, y, x, s, n);
}

void buf_delete(Buffer *b, size_t y, size_t x, size_t n)
{
    if (n == 0)
        return;
    undo_record(&b->undo, OP_DELETE, y, x, b->lines[y].s + x, n);
    raw_delete(b, y, x, n);
}

void buf_split(Buffer *b, size_t y, size_t x)
{
    raw_split(b, y, x);
    undo_record(&b->undo, OP_SPLIT, y, x, NULL, 0);
}

void buf_join(Buffer *b, size_t y)
{
    size_t x = b->lines[y].len;

    raw_join(b, y);
    undo_record(&b->undo, OP_JOIN, y, x, NULL, 0);
}

/* ---- undo -------------------------------------------------------------- */

void buf_undo_begin(Buffer *b, size_t cy, size_t cx)
{
    undo_begin(&b->undo, cy, cx);
}

void buf_undo_cursor(Buffer *b, size_t cy, size_t cx)
{
    undo_cursor(&b->undo, cy, cx);
}

void buf_undo_close(Buffer *b)
{
    undo_close(&b->undo);
}

static void apply_op(Buffer *b, const Op *op, int inverse)
{
    switch (op->kind) {
    case OP_INSERT:
        if (inverse)
            raw_delete(b, op->y, op->x, op->n);
        else
            raw_insert(b, op->y, op->x, op->text, op->n);
        break;
    case OP_DELETE:
        if (inverse)
            raw_insert(b, op->y, op->x, op->text, op->n);
        else
            raw_delete(b, op->y, op->x, op->n);
        break;
    case OP_SPLIT:
        if (inverse)
            raw_join(b, op->y);
        else
            raw_split(b, op->y, op->x);
        break;
    case OP_JOIN:
        if (inverse)
            raw_split(b, op->y, op->x);
        else
            raw_join(b, op->y);
        break;
    }
}

int buf_undo(Buffer *b, size_t *cy, size_t *cx)
{
    Undo *u = &b->undo;
    UndoGroup *g;
    size_t i;

    undo_close(u);
    if (u->cur == 0)
        return 0;
    g = &u->groups[--u->cur];
    for (i = g->nops; i-- > 0;)
        apply_op(b, &g->ops[i], 1);
    *cy = g->cy_before;
    *cx = g->cx_before;
    b->modified = u->cur != u->saved_at;
    return 1;
}

int buf_redo(Buffer *b, size_t *cy, size_t *cx)
{
    Undo *u = &b->undo;
    UndoGroup *g;
    size_t i;

    undo_close(u);
    if (u->cur >= u->ngroups)
        return 0;
    g = &u->groups[u->cur++];
    for (i = 0; i < g->nops; i++)
        apply_op(b, &g->ops[i], 0);
    *cy = g->cy_after;
    *cx = g->cx_after;
    b->modified = u->cur != u->saved_at;
    return 1;
}

/* ---- multi-line helpers, built on the primitives ----------------------- */

char *buf_get_range(const Buffer *b, size_t y0, size_t x0, size_t y1, size_t x1, size_t *n)
{
    SBuf out = SBUF_INIT;
    size_t y;

    for (y = y0; y <= y1; y++) {
        const Line *l = &b->lines[y];
        size_t from = y == y0 ? x0 : 0;
        size_t to = y == y1 ? x1 : l->len;

        if (to > from)
            sbuf_add(&out, l->s + from, to - from);
        if (y < y1)
            sbuf_add(&out, "\n", 1);
    }
    *n = out.len;
    return out.p ? out.p : xmalloc(1);
}

void buf_delete_range(Buffer *b, size_t y0, size_t x0, size_t y1, size_t x1)
{
    size_t y;

    if (y0 == y1) {
        buf_delete(b, y0, x0, x1 - x0);
        return;
    }
    /* empty the middle lines first, so that the joins below only splice
     * the head of the first line onto the tail of the last */
    buf_delete(b, y1, 0, x1);
    for (y = y0 + 1; y < y1; y++)
        buf_delete(b, y, 0, b->lines[y].len);
    buf_delete(b, y0, x0, b->lines[y0].len - x0);
    for (y = y0; y < y1; y++)
        buf_join(b, y0);
}

void buf_insert_text(Buffer *b, size_t *y, size_t *x, const char *s, size_t n)
{
    while (n > 0) {
        const char *nl = memchr(s, '\n', n);
        size_t seg = nl ? (size_t)(nl - s) : n;

        buf_insert(b, *y, *x, s, seg);
        *x += seg;
        s += seg;
        n -= seg;
        if (nl) {
            buf_split(b, *y, *x);
            (*y)++;
            *x = 0;
            s++;
            n--;
        }
    }
}

void buf_delete_lines(Buffer *b, size_t y0, size_t y1)
{
    size_t y, i, count = y1 - y0 + 1;

    /* empty every line, then join the empty ones away: each join removes one line */
    for (y = y0; y <= y1; y++)
        buf_delete(b, y, 0, b->lines[y].len);
    if (y1 + 1 < b->nlines) {
        for (i = 0; i < count; i++)
            buf_join(b, y0);
    } else if (y0 > 0) {
        for (i = 0; i < count; i++)
            buf_join(b, y0 - 1);
    } else {
        for (i = 1; i < count; i++)
            buf_join(b, 0);
    }
}

void buf_insert_lines(Buffer *b, size_t y, int after, const char *s, size_t n)
{
    size_t yy, xx = 0;

    if (after) {
        buf_split(b, y, b->lines[y].len);
        yy = y + 1;
    } else {
        buf_split(b, y, 0);
        yy = y;
    }
    buf_insert_text(b, &yy, &xx, s, n);
}
