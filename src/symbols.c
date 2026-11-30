#include "sys.h"
#include "symbols.h"
#include "files.h"
#include "util.h"

#include <ctype.h>
#include <dirent.h>
#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

/* ---- patterns ----------------------------------------------------------- */

static int is_idc(unsigned char c)
{
    return isalnum(c) || c == '_' || c >= 0x80;
}

static int is_blank(char c)
{
    return c == ' ' || c == '\t';
}

/* Words that start a statement or an expression: never the name or the type of a definition. */
static int is_reject(const char *w, size_t n)
{
    static const char list[] =
        " if else elif elseif for foreach while switch catch return new throw delete typeof "
        "sizeof do try with match using case goto in of echo print yield await and or not as "
        "def class function fn var let const import from ";
    char tmp[34];

    if (n == 0)
        return 1;
    if (n > 12)                 /* longer than any word of the list */
        return 0;
    tmp[0] = ' ';
    memcpy(tmp + 1, w, n);
    tmp[n + 1] = ' ';
    tmp[n + 2] = '\0';
    return strstr(list, tmp) != NULL;
}

static void put(char *dst, size_t cap, const char *s, size_t n)
{
    if (n >= cap)
        n = cap - 1;
    memcpy(dst, s, n);
    dst[n] = '\0';
}

/* Skips <...> on the line; i is at the '<'. */
static size_t skip_angle(const char *s, size_t len, size_t i)
{
    int depth = 0;
    size_t j;

    for (j = i; j < len; j++) {
        if (s[j] == '<')
            depth++;
        else if (s[j] == '>' && --depth == 0)
            return j + 1;
        else if (s[j] == ';' || s[j] == '{')
            break;
    }
    return i;
}

/* One literal item: alternatives a|b|c, each an identifier-like word or punctuation. */
static int lit_match(const char *p, size_t pl, const char *s, size_t len, size_t *i)
{
    size_t a = 0;

    while (a <= pl) {
        size_t e = a;

        while (e < pl && p[e] != '|')
            e++;
        if (e > a) {
            size_t al = e - a;

            if (*i + al <= len && memcmp(s + *i, p + a, al) == 0 &&
                (!is_idc((unsigned char)p[e - 1]) || *i + al == len ||
                 !is_idc((unsigned char)s[*i + al]))) {
                *i += al;
                return 1;
            }
        }
        a = e + 1;
    }
    return 0;
}

/* One qualified name at *pi (an optional "?" or leading "\\", then segments joined by "\\" or
 * "::"): *qs where it starts, *ls where its last segment starts. */
static int qual_name(const char *s, size_t len, size_t *pi, size_t *qs, size_t *ls)
{
    size_t i = *pi, st;

    if (i < len && s[i] == '?')
        i++;
    if (i < len && s[i] == '\\')
        i++;
    *qs = i;
    for (;;) {
        st = i;
        while (i < len && is_idc((unsigned char)s[i]))
            i++;
        if (i == st)
            return 0;
        *ls = st;
        if (i < len && s[i] == '\\')
            i++;
        else if (i + 1 < len && s[i] == ':' && s[i + 1] == ':' && i + 2 < len &&
                 is_idc((unsigned char)s[i + 2]))
            i += 2;
        else if (i + 1 < len && s[i] == '.' && is_idc((unsigned char)s[i + 1]))
            i++;                        /* Java's java.util.List, Go's pkg.Type */
        else
            break;
    }
    *pi = i;
    return 1;
}

int pat_match(const char *pat, const char *s, size_t len, size_t from, PatMatch *m)
{
    const char *p = pat;
    size_t i = from;
    int kw = 0;                 /* the item before was a keyword written in the pattern (fn, def) */

    memset(m, 0, sizeof *m);
    while (*p) {
        const char *e;
        size_t il;
        int was_kw = kw;

        while (*p == ' ')
            p++;
        if (!*p)
            break;
        for (e = p; *e && *e != ' '; e++)
            ;
        il = (size_t)(e - p);
        while (i < len && is_blank(s[i]))
            i++;
        if (il == 1 && *p == '@') {
            size_t st = i;

            if (i >= len || !is_idc((unsigned char)s[i]) || isdigit((unsigned char)s[i]))
                return 0;
            /* a dash between two name characters is part of it: YAML's runs-on, max-age */
            while (i < len && (is_idc((unsigned char)s[i]) ||
                               (s[i] == '-' && i + 1 < len && is_idc((unsigned char)s[i + 1]) &&
                                is_idc((unsigned char)s[i - 1]))))
                i++;
            /* "new" never names a definition, except right after a keyword: fn new */
            if (is_reject(s + st, i - st) && !(was_kw && !(i - st == 2 && memcmp(s + st, "if", 2) == 0)))
                return 0;
            put(m->name, sizeof m->name, s + st, i - st);
        } else if (il == 1 && *p == '%') {
            size_t qs, ls, qe;
            int got = 0;

            /* a pointer or a reference to a type: *Server, &Point, &mut Point; a slice or an
             * array of it: []string, [4]*Node (the element type is kept) */
            for (;;) {
                while (i < len && (s[i] == '*' || s[i] == '&'))
                    i++;
                if (i + 1 < len && s[i] == '[') {
                    size_t k = i + 1;

                    while (k < len && isdigit((unsigned char)s[k]))
                        k++;
                    if (k < len && s[k] == ']') {
                        i = k + 1;
                        continue;
                    }
                }
                break;
            }
            if (i + 4 < len && memcmp(s + i, "mut ", 4) == 0 && s[i - 1] == '&')
                i += 4;
            /* a type, or a union (A|B|null) of which the first real type is kept */
            for (;;) {
                size_t from_bar = i;

                if (!qual_name(s, len, &i, &qs, &ls)) {
                    if (!got)
                        return 0;
                    i = from_bar - 1;
                    break;
                }
                qe = i;
                /* a keyword is no type, but the last part of a qualified name is (Point::new) */
                if (!is_reject(s + ls, qe - ls) || ls > qs) {
                    size_t n = qe - ls;
                    int nullish = (n == 4 && (memcmp(s + ls, "null", 4) == 0 ||
                                              memcmp(s + ls, "void", 4) == 0)) ||
                                  (n == 5 && memcmp(s + ls, "false", 5) == 0);

                    if (!got || (!nullish && m->type[0] != '\0' &&
                                 (strcmp(m->type, "null") == 0 || strcmp(m->type, "void") == 0 ||
                                  strcmp(m->type, "false") == 0))) {
                        put(m->type, sizeof m->type, s + ls, n);
                        put(m->qual, sizeof m->qual, s + qs, qe - qs);
                    }
                    got = 1;
                } else if (!got) {
                    return 0;
                }
                if (i < len && s[i] == '<')
                    i = skip_angle(s, len, i);
                /* Java's arrays: String[] args, int[][] m */
                while (i + 1 < len && s[i] == '[' && s[i + 1] == ']')
                    i += 2;
                if (i + 1 < len && s[i] == '|' &&
                    (is_idc((unsigned char)s[i + 1]) || s[i + 1] == '\\' || s[i + 1] == '?'))
                    i++;
                else
                    break;
            }
            while (i < len && (is_blank(s[i]) || s[i] == '*' || s[i] == '&'))
                i++;
        } else if (il == 1 && *p == '^') {
            int depth = 1;
            size_t st = i, k = 0;

            while (i < len) {
                if (s[i] == '(')
                    depth++;
                else if (s[i] == ')' && --depth == 0)
                    break;
                i++;
            }
            for (; st < i && k + 1 < sizeof m->params; st++) {
                if (is_blank(s[st]) && (k == 0 || m->params[k - 1] == ' '))
                    continue;
                m->params[k++] = is_blank(s[st]) ? ' ' : s[st];
            }
            while (k > 0 && m->params[k - 1] == ' ')
                k--;
            m->params[k] = '\0';
            if (i < len)
                i++;
        } else if (il == 1 && *p == '~') {
            size_t st;
            char q;

            while (i < len && s[i] != '\'' && s[i] != '"' && s[i] != '`')
                i++;
            if (i >= len)
                return 0;
            q = s[i++];
            st = i;
            while (i < len && s[i] != q)
                i++;
            if (i >= len)
                return 0;
            put(m->path, sizeof m->path, s + st, i - st);
            i++;
        } else if (il == 1 && *p == '&') {
            size_t st = i, k = 0, dots = 0;

            while (i < len && (is_idc((unsigned char)s[i]) || s[i] == '.'))
                i++;
            if (i == st)
                return 0;
            /* leading dots: one is the current directory, each more goes up */
            while (st < i && s[st] == '.') {
                st++;
                dots++;
            }
            if (dots > 0) {
                memcpy(m->path, "./", 2);
                k = 2;
                while (dots-- > 1 && k + 3 < sizeof m->path) {
                    memcpy(m->path + k, "../", 3);
                    k += 3;
                }
            }
            for (; st < i && k + 1 < sizeof m->path; st++)
                m->path[k++] = s[st] == '.' ? '/' : s[st];
            m->path[k] = '\0';
        } else if (il > 1 && p[0] == '!') {
            put(m->type, sizeof m->type, p + 1, il - 1);    /* sets the type: "x = 'a' !str" */
        } else if (il == 2 && p[0] == '$' && p[1] == '$') {
            if (i < len)
                return 0;               /* end of line */
        } else if (il > 1 && p[0] == '=') {
            size_t j = i;               /* look ahead without consuming */

            if (!lit_match(p + 1, il - 1, s, len, &j))
                return 0;
        } else if (il == 2 && p[0] == '<' && p[1] == '>') {
            if (i < len && s[i] == '<')
                i = skip_angle(s, len, i);
        } else {
            int mod = 0;
            size_t pl = il;

            if (is_idc((unsigned char)p[0]) && (p[il - 1] == '*' || p[il - 1] == '?')) {
                mod = p[il - 1];
                pl--;
            }
            if (mod) {
                /* a modifier word only counts when a name follows ("get x" but not "get(x)") */
                for (;;) {
                    size_t j = i, k;

                    if (!lit_match(p, pl, s, len, &j))
                        break;
                    k = j;
                    /* Rust: pub(crate), pub(super), pub(in path) are pub */
                    if (pl == 3 && memcmp(p, "pub", 3) == 0 && k < len && s[k] == '(') {
                        const char *z = memchr(s + k, ')', len - k);

                        if (z)
                            k = (size_t)(z - s) + 1;
                    }
                    while (k < len && is_blank(s[k]))
                        k++;
                    if (k >= len || !(is_idc((unsigned char)s[k]) || s[k] == '$' || s[k] == '&' ||
                                      s[k] == '*' || s[k] == '\\' || s[k] == '?' || s[k] == '<'))
                        break;
                    i = k;
                    if (mod == '?')
                        break;
                }
            } else if (!lit_match(p, pl, s, len, &i)) {
                return 0;
            }
        }
        kw = il >= 2 && isalpha((unsigned char)p[0]) && p[il - 1] != '?' && p[il - 1] != '*';
        /* after the . or : of a member any word is a name: Lua's function M.new */
        kw = kw || (il == 1 && (*p == '.' || *p == ':'));
        p = e;
    }
    m->end = i;
    return 1;
}

/* ---- building an index -------------------------------------------------- */

static long ix_add(SymIndex *x, int kind, const char *name, const char *sig, const char *ret,
                   long owner, size_t y)
{
    Sym *s;

    if (x->n == x->cap) {
        x->cap = x->cap ? x->cap * 2 : 64;
        x->v = xrealloc(x->v, x->cap * sizeof *x->v);
    }
    s = &x->v[x->n];
    s->name = xstrdup(name);
    s->sig = xstrdup(sig);
    s->ret = xstrdup(ret);
    s->kind = kind;
    s->owner = owner;
    s->hidden = 0;
    s->y0 = y;
    s->y1 = (size_t)-1;
    return (long)x->n++;
}

static void ix_inc(SymIndex *x, const char *spec)
{
    size_t i;

    for (i = 0; i < x->ninc; i++)
        if (strcmp(x->inc[i], spec) == 0)
            return;
    if (x->ninc >= 64)
        return;
    x->inc = xrealloc(x->inc, (x->ninc + 1) * sizeof *x->inc);
    x->inc[x->ninc++] = xstrdup(spec);
}

void sym_index_free(SymIndex *x)
{
    size_t i;

    if (!x)
        return;
    for (i = 0; i < x->n; i++) {
        free(x->v[i].name);
        free(x->v[i].sig);
        free(x->v[i].ret);
    }
    for (i = 0; i < x->ninc; i++) {
        free(x->inc[i]);
        if (x->incp)
            free(x->incp[i]);
    }
    free(x->v);
    free(x->inc);
    free(x->incp);
    free(x->key);
    free(x);
}

/* Reduces a type as written ("?Foo", "\App\Foo|null", "Foo[]") to a class name; "" if unknown. */
static void norm_type(const char *t, char *out, size_t cap)
{
    size_t i = 0, n = 0, st;

    out[0] = '\0';
    for (;;) {
        while (t[i] == '?' || t[i] == '\\' || t[i] == ' ')
            i++;
        st = i;
        while (is_idc((unsigned char)t[i]) || t[i] == '\\' || t[i] == '.' ||
               (t[i] == ':' && t[i + 1] == ':'))
            i += t[i] == ':' ? 2 : 1;
        n = i - st;
        if (n == 0 || t[i] == '[')
            return;
        /* the last segment of a qualified name */
        while (n > 0) {
            size_t k = n;

            while (k > 0 && t[st + k - 1] != '\\' && t[st + k - 1] != '.' && t[st + k - 1] != ':')
                k--;
            if (k == 0)
                break;
            st += k;
            n -= k;
        }
        if (!((n == 4 && memcmp(t + st, "null", 4) == 0) || (n == 4 && memcmp(t + st, "void", 4) == 0))) {
            put(out, cap, t + st, n);
            return;
        }
        if (t[i] != '|')
            return;
        i++;
    }
}

/* The type named by a @return / @var / @type tag in the comment lines right above line y. */
static void doc_type(const Buffer *b, size_t y, char *out, size_t cap)
{
    size_t k;

    out[0] = '\0';
    for (k = 1; k <= 12 && k <= y; k++) {
        const Line *l = &b->lines[y - k];
        size_t i = 0, j;

        while (i < l->len && is_blank(l->s[i]))
            i++;
        if (i >= l->len || (l->s[i] != '*' && l->s[i] != '/' && l->s[i] != '#'))
            break;
        for (j = i; j + 1 < l->len; j++) {
            static const char *const tags[] = { "return", "var", "type" };
            size_t t;

            if (l->s[j] != '@')
                continue;
            for (t = 0; t < 3; t++) {
                size_t tl = strlen(tags[t]), a = j + 1 + tl;

                if (a > l->len || memcmp(l->s + j + 1, tags[t], tl) != 0)
                    continue;
                while (a < l->len && (is_blank(l->s[a]) || l->s[a] == '{'))
                    a++;
                {
                    char tmp[PM_NAME];
                    size_t e = a, n = 0;

                    while (e < l->len && n + 1 < sizeof tmp &&
                           (is_idc((unsigned char)l->s[e]) || strchr("\\|?[]<>.:", l->s[e])))
                        tmp[n++] = l->s[e++];
                    tmp[n] = '\0';
                    norm_type(tmp, out, cap);
                    if (out[0])
                        return;
                }
            }
        }
    }
}

enum { F_GLOBAL, F_CLASS, F_OTHER };

typedef struct {
    int kind;
    long owner;                 /* the class a block belongs to (also for method bodies) */
    long indent;
} Frame;

#define MAX_FRAMES 48
#define DOC_MAX 96
static const char *last_segment(const char *q);
static const char *strstr_len(const char *hay, size_t n, const char *needle);
static int token_start(const char *s, size_t i);

typedef struct {
    SymIndex *x;
    const Buffer *b;
    const SynRule *r;
    size_t nr;
    int indent;
    Frame fr[MAX_FRAMES];
    size_t nf, over;
    int pend;                   /* the next '{' opens this kind of block (-1: none) */
    long pend_owner;
    size_t last_code;
    struct {                    /* members declared in the doc comment above the next class */
        int method;             /* 1 method, 0 property, 2 @see (sig: the qualified class) */
        char name[PM_NAME], sig[PM_PARAMS], ret[PM_NAME];
        size_t y;
    } doc[DOC_MAX];
    size_t ndoc;
    int has_doc;                /* the language has docmember rules */
    int data;                   /* JSON: the keys at every level, not only outside the blocks */
} Build;

static void push(Build *B, int kind, long owner, long indent)
{
    if (B->nf < MAX_FRAMES) {
        B->fr[B->nf].kind = kind;
        B->fr[B->nf].owner = owner;
        B->fr[B->nf].indent = indent;
        B->nf++;
    } else {
        B->over++;
    }
}

/* Closes a block at line y; after is where the text following its '}' starts (typedef names). */
static void pop(Build *B, size_t y, const char *s, size_t len, size_t after)
{
    Frame f;

    if (B->over) {
        B->over--;
        return;
    }
    if (B->nf <= 1)
        return;
    f = B->fr[--B->nf];
    if (f.kind == F_CLASS && f.owner >= 0) {
        Sym *c = &B->x->v[f.owner];

        c->y1 = y;
        if (c->name[0] == '\0' && s) {
            PatMatch m;

            if (pat_match("@", s, len, after, &m)) {
                free(c->name);
                c->name = xstrdup(m.name);
            }
        }
    }
}

static void add_prop(Build *B, long owner, const char *name, const char *ret, size_t y)
{
    SymIndex *x = B->x;
    size_t i;

    for (i = (size_t)owner + 1; i < x->n; i++)
        if (x->v[i].owner == owner && x->v[i].kind == RULE_PROP &&
            strcmp(x->v[i].name, name) == 0) {
            if (ret[0] && !x->v[i].ret[0]) {
                free(x->v[i].ret);
                x->v[i].ret = xstrdup(ret);
            }
            return;
        }
    ix_add(x, RULE_PROP, name, "", ret, owner, y);
}

/* A definition starting at i. Returns its kind (RULE_*) or -1; *end is where it ends. */
static int try_decl(Build *B, size_t y, const char *s, size_t len, size_t i, size_t *end)
{
    const Frame *top = &B->fr[B->nf - 1];
    size_t k;
    PatMatch m;

    for (k = 0; k < B->nr; k++) {
        int kind = B->r[k].kind;
        long owner = top->kind == F_CLASS ? top->owner : -1;
        char ret[PM_NAME];

        if (kind > RULE_NS && kind != RULE_RECV)
            continue;
        if (kind == RULE_RECV && top->kind != F_GLOBAL)
            continue;
        if ((kind == RULE_METHOD || kind == RULE_PROP) && top->kind != F_CLASS)
            continue;
        if (kind == RULE_VAR && top->kind != F_GLOBAL)
            continue;
        if (!pat_match(B->r[k].pat, s, len, i, &m))
            continue;
        /* a quoted name ("name": in JSON) when the pattern has no @ */
        if (m.name[0] == '\0' && m.path[0] && kind == RULE_CONST)
            put(m.name, sizeof m.name, m.path, strlen(m.path));
        if (kind != RULE_CLASS && kind != RULE_NS && m.name[0] == '\0')
            continue;
        *end = m.end;
        if (kind == RULE_NS) {
            B->pend = F_GLOBAL;
            B->pend_owner = -1;
            return kind;
        }
        if (kind == RULE_CLASS) {
            size_t d;

            B->pend_owner = ix_add(B->x, RULE_CLASS, m.name, "", m.type, -1, y);
            B->pend = F_CLASS;
            for (d = 0; d < B->ndoc; d++) {
                if (B->doc[d].method == 2) {
                    /* a Laravel facade forwards to the classes of its @see tags: they are
                     * loaded with the file and searched for members (nameless entry) */
                    char spec[PM_PARAMS + 1];

                    if (strcmp(m.type, "Facade") != 0)
                        continue;
                    spec[0] = ':';
                    put(spec + 1, PM_PARAMS, B->doc[d].sig, strlen(B->doc[d].sig));
                    ix_inc(B->x, spec);
                    ix_add(B->x, RULE_VAR, "", "@see", last_segment(B->doc[d].sig),
                           B->pend_owner, B->doc[d].y);
                } else if (B->doc[d].method)
                    ix_add(B->x, RULE_METHOD, B->doc[d].name, B->doc[d].sig, B->doc[d].ret,
                           B->pend_owner, B->doc[d].y);
                else
                    add_prop(B, B->pend_owner, B->doc[d].name, B->doc[d].ret, B->doc[d].y);
            }
            B->ndoc = 0;
            return kind;
        }
        B->ndoc = 0;
        if (kind == RULE_RECV) {
            /* func (s *Server) Start(...): a method of Server, which may come later in the
             * file; the type is kept in ret until the end of the build (resolve_recv) */
            char mark[PM_NAME + 1];

            mark[0] = '\x01';
            put(mark + 1, sizeof mark - 1, m.type, strlen(m.type));
            ix_add(B->x, RULE_METHOD, m.name, m.params, mark, -1, y);
            return RULE_METHOD;
        }
        if (kind == RULE_FUNC && owner >= 0)
            kind = RULE_METHOD;
        if (m.type[0])
            put(ret, sizeof ret, m.type, strlen(m.type));
        else
            doc_type(B->b, y, ret, sizeof ret);
        if (kind == RULE_PROP) {
            add_prop(B, owner, m.name, ret, y);
        } else {
            const char *sg = m.params;

            /* the receiver is not an argument the caller writes (self, &self, &mut self) */
            if (*sg == '&')
                sg++;
            if (strncmp(sg, "mut self", 8) == 0 && (sg[8] == ',' || sg[8] == '\0'))
                sg += 4;
            if (strncmp(sg, "self", 4) == 0 && (sg[4] == ',' || sg[4] == '\0'))
                sg += sg[4] == ',' ? 5 : 4;
            else if (sg != m.params && m.params[0] == '&')
                sg = m.params;              /* & of something else: keep it */
            while (*sg == ' ')
                sg++;
            {
                long ni = ix_add(B->x, kind, m.name, sg, ret, owner, y);
                size_t a;

                /* hidden from outside the class: a facade does not forward it */
                for (a = i; a < m.end && a < len; a++)
                    if (token_start(s, a) && (strncmp(s + a, "private", 7) == 0 ||
                                              strncmp(s + a, "protected", 9) == 0))
                        B->x->v[ni].hidden = 1;
            }
        }
        return kind;
    }
    return -1;
}

/* Includes and attributes (members created by assignments in methods) anywhere in a line. */
static int try_other(Build *B, size_t y, const char *s, size_t len, size_t i, size_t *end)
{
    const Frame *top = &B->fr[B->nf - 1];
    size_t k;
    PatMatch m;

    for (k = 0; k < B->nr; k++) {
        int kind = B->r[k].kind;

        if (kind != RULE_INCLUDE && kind != RULE_ATTR)
            continue;
        if (kind == RULE_ATTR && top->owner < 0)
            continue;
        if (!pat_match(B->r[k].pat, s, len, i, &m))
            continue;
        *end = m.end;
        if (kind == RULE_INCLUDE) {
            if (!m.path[0] && !m.type[0] && m.name[0] && m.name[0] >= 'A' && m.name[0] <= 'Z') {
                /* "Name ::": a class named by a static access (include @ ::) */
                put(m.type, sizeof m.type, m.name, strlen(m.name));
            }
            if (m.path[0]) {
                ix_inc(B->x, m.path);
            } else if (m.type[0]) {
                char spec[PM_PATH + 1];

                /* Foo:: names a class; self::, static:: and parent:: do not */
                if (strcmp(m.type, "self") == 0 || strcmp(m.type, "static") == 0 ||
                    strcmp(m.type, "parent") == 0)
                    continue;

                spec[0] = ':';
                put(spec + 1, sizeof spec - 1, m.qual[0] ? m.qual : m.type,
                    strlen(m.qual[0] ? m.qual : m.type));
                ix_inc(B->x, spec);
            } else {
                continue;
            }
        } else {
            if (m.name[0] == '\0')
                continue;
            add_prop(B, top->owner, m.name, m.type, y);
        }
        return 1;
    }
    return 0;
}

static int token_start(const char *s, size_t i);
static const char *last_segment(const char *q);

/* @method / @property tags in a comment line: the members of the class that follows. */
static void scan_doc(Build *B, size_t y, const char *s, size_t len, const uint8_t *cls)
{
    size_t i, k;
    PatMatch m;

    for (i = 0; i < len && B->ndoc < DOC_MAX; i++) {
        if (s[i] != '@' || cls[i] != SC_COMMENT)
            continue;
        for (k = 0; k < B->nr; k++) {
            int see;

            if (B->r[k].kind != RULE_DOC || !pat_match(B->r[k].pat, s, len, i, &m))
                continue;
            see = m.name[0] == '\0' && m.qual[0] != '\0';
            if (m.name[0] == '\0' && !see)
                continue;
            B->doc[B->ndoc].method = see ? 2 : strchr(B->r[k].pat, '(') != NULL;
            put(B->doc[B->ndoc].name, PM_NAME, m.name, strlen(m.name));
            put(B->doc[B->ndoc].sig, PM_PARAMS, see ? m.qual : m.params,
                strlen(see ? m.qual : m.params));
            put(B->doc[B->ndoc].ret, PM_NAME, m.type, strlen(m.type));
            B->doc[B->ndoc].y = y;
            B->ndoc++;
            break;
        }
    }
}

static int token_start(const char *s, size_t i)
{
    unsigned char c = (unsigned char)s[i];

    return (is_idc(c) || c == '#' || c == '$') && (i == 0 || !is_idc((unsigned char)s[i - 1]));
}

/* The rest of a line for the rules that may match anywhere. */
static void scan_rest(Build *B, size_t y, const char *s, size_t len, const uint8_t *cls, size_t i)
{
    while (i < len) {
        size_t end;

        if (cls[i] != SC_COMMENT && token_start(s, i) && try_other(B, y, s, len, i, &end) &&
            end > i) {
            i = end;
            continue;
        }
        i++;
    }
}

static void scan_braces(Build *B, size_t y, const char *s, size_t len, const uint8_t *cls)
{
    size_t i = 0;
    int stmt = 1;

    while (i < len) {
        unsigned char c = (unsigned char)s[i];
        size_t end = 0;

        if (is_blank((char)c)) {
            i++;
        } else if (cls[i] == SC_COMMENT) {
            i++;
        } else if (cls[i] == SC_STRING) {
            while (i < len && cls[i] == SC_STRING)
                i++;
            stmt = 0;
        } else if (c == '{') {
            const Frame *top = &B->fr[B->nf - 1];

            if (B->pend >= 0)
                push(B, B->pend, B->pend_owner, 0);
            else
                push(B, F_OTHER, top->owner, 0);
            B->pend = -1;
            stmt = 1;
            i++;
        } else if (c == '}') {
            pop(B, y, s, len, i + 1);
            stmt = 1;
            i++;
        } else if (c == ';') {
            B->pend = -1;
            stmt = 1;
            i++;
        } else if (c == '<' && i + 1 < len && s[i + 1] == '?') {
            i += i + 4 < len && s[i + 2] == 'p' ? 5 : 2;     /* <?php, <?= */
            stmt = 1;
        } else if (c == '?' && i + 1 < len && s[i + 1] == '>') {
            i += 2;
            stmt = 1;
        } else {
            if (stmt && (B->fr[B->nf - 1].kind != F_OTHER || B->data) && B->over == 0 &&
                try_decl(B, y, s, len, i, &end) >= 0 && end > i) {
                i = end;
                stmt = 0;
                continue;
            }
            if (token_start(s, i) && try_other(B, y, s, len, i, &end) && end > i) {
                i = end;
                stmt = 0;
                continue;
            }
            if (is_idc(c))
                while (i < len && is_idc((unsigned char)s[i]))
                    i++;
            else
                i++;
            stmt = 0;
        }
    }
}

static void scan_indent(Build *B, size_t y, const char *s, size_t len, const uint8_t *cls)
{
    size_t first = 0, end = 0;
    long col = 0;
    int kind = -1;

    while (first < len && is_blank(s[first])) {
        col = s[first] == '\t' ? (col / 8 + 1) * 8 : col + 1;
        first++;
    }
    if (first >= len || cls[first] == SC_COMMENT || cls[first] == SC_STRING)
        return;
    while (B->nf > 1 && B->fr[B->nf - 1].indent >= col)
        pop(B, B->last_code, NULL, 0, 0);
    B->last_code = y;
    B->pend = -1;
    if (B->fr[B->nf - 1].kind != F_OTHER)
        kind = try_decl(B, y, s, len, first, &end);
    if (kind == RULE_CLASS) {
        push(B, F_CLASS, B->pend_owner, col);
    } else if (kind == RULE_FUNC || kind == RULE_METHOD) {
        push(B, F_OTHER, B->fr[B->nf - 1].owner, col);
    }
    B->pend = -1;
    scan_rest(B, y, s, len, cls, kind >= 0 && end > first ? end : first);
}

/* The methods written outside their type (decl recv) get the class of that name as owner; one
 * whose type is in another file (of the same Go package) keeps the mark "\x01Type" in ret, and
 * members_of finds it from there. */
static void resolve_recv(SymIndex *x)
{
    size_t i, k;

    for (i = 0; i < x->n; i++) {
        Sym *s = &x->v[i];

        if (s->ret[0] != '\x01')
            continue;
        for (k = 0; k < x->n; k++)
            if (x->v[k].kind == RULE_CLASS && x->v[k].owner < 0 && strcmp(x->v[k].name, s->ret + 1) == 0)
                break;
        if (k < x->n) {
            s->owner = (long)k;
            s->ret[0] = '\0';
        }
    }
}

/* A facade with no @see tag (October's, older packages'): the class it resolves to is told by a
 * "Resolves to: - Ns\\Class" comment, or returned by getFacadeAccessor (Class::class or a string
 * with a backslash); it becomes the facade's @see. */
static void facade_targets(SymIndex *x, const Buffer *b)
{
    size_t i, j, n = x->n, y;

    for (i = 0; i < n; i++) {
        const Sym *c = &x->v[i];
        int seen = 0, after = 0;
        char found[PM_PARAMS];

        if (c->kind != RULE_CLASS || strcmp(c->ret, "Facade") != 0)
            continue;
        for (j = i + 1; j < x->n && !seen; j++)
            seen = x->v[j].owner == (long)i && strcmp(x->v[j].sig, "@see") == 0;
        if (seen)
            continue;
        found[0] = '\0';
        for (y = c->y0; y < b->nlines && y <= c->y1 && !found[0]; y++) {
            const char *s = b->lines[y].s, *p;
            size_t len = b->lines[y].len, k = 0, e;

            while (k < len && (s[k] == ' ' || s[k] == '\t' || s[k] == '*'))
                k++;
            if (strstr_len(s, len, "Resolves to:")) {
                after = 1;
                continue;
            }
            if (after && k + 2 < len && s[k] == '-' && s[k + 1] == ' ') {
                for (k += 2; k < len && s[k] == '\\'; k++)
                    ;
                for (e = k; e < len && (is_idc((unsigned char)s[e]) || s[e] == '\\'); e++)
                    ;
                if (e > k)
                    put(found, sizeof found, s + k, e - k);
                continue;
            }
            after = 0;
            if ((p = strstr_len(s, len, "return ")) == NULL || y < c->y0)
                continue;
            k = (size_t)(p - s) + 7;
            if (k < len && (s[k] == '\'' || s[k] == '"')) {
                char q = s[k++];

                for (e = k; e < len && s[e] != q; e++)
                    ;
                if (e < len && memchr(s + k, '\\', e - k)) {
                    while (k < e && s[k] == '\\')
                        k++;
                    put(found, sizeof found, s + k, e - k);
                    /* 'Ns\\Class' in a single-quoted string is written with doubled backslashes */
                    {
                        char *r = found, *w = found;

                        for (; *r; r++)
                            if (!(*r == '\\' && r[1] == '\\'))
                                *w++ = *r;
                        *w = '\0';
                    }
                }
            } else {
                for (e = k; e < len && (is_idc((unsigned char)s[e]) || s[e] == '\\'); e++)
                    ;
                if (e > k && e + 7 <= len && memcmp(s + e, "::class", 7) == 0) {
                    while (k < e && s[k] == '\\')
                        k++;
                    put(found, sizeof found, s + k, e - k);
                }
            }
        }
        if (found[0]) {
            char spec[PM_PARAMS + 1];

            spec[0] = ':';
            put(spec + 1, PM_PARAMS, found, strlen(found));
            ix_inc(x, spec);
            ix_add(x, RULE_VAR, "", "@see", last_segment(found), (long)i, c->y0);
        }
    }
}

/* The types written with an alias of the file ("use A\\Filesystem as FilesystemBase", "extends
 * FilesystemBase") become the class itself, so that other files find it by its name. */
static void resolve_aliases(SymIndex *x, const Buffer *b, const SynRule *r, size_t nr)
{
    size_t y, i, k, n = b->nlines < 400 ? b->nlines : 400, na = 0;
    char al[16][PM_NAME], ty[16][PM_NAME];

    for (k = 0; k < nr && r[k].kind != RULE_ALIAS; k++)
        ;
    if (k == nr)
        return;
    for (y = 0; y < n && na < 16; y++) {
        const Line *l = &b->lines[y];

        for (i = 0; i < l->len && na < 16; i++) {
            PatMatch m;

            if (!token_start(l->s, i))
                continue;
            for (k = 0; k < nr; k++)
                if (r[k].kind == RULE_ALIAS && pat_match(r[k].pat, l->s, l->len, i, &m) && m.name[0] &&
                    m.type[0] && strcmp(m.name, m.type) != 0) {
                    put(al[na], PM_NAME, m.name, strlen(m.name));
                    put(ty[na++], PM_NAME, m.type, strlen(m.type));
                    break;
                }
        }
    }
    for (i = 0; i < x->n && na; i++)
        for (k = 0; k < na; k++)
            if (x->v[i].ret[0] && strcmp(x->v[i].ret, al[k]) == 0) {
                free(x->v[i].ret);
                x->v[i].ret = xstrdup(ty[k]);
                break;
            }
}

/* Java: the constants of an enum (RED, GREEN("g"), BLUE { ... };) are the names at the start of
 * its body, before the first ";", as members of the enum. */
static void java_enums(SymIndex *x, const Buffer *b)
{
    size_t i, n = x->n;

    for (i = 0; i < n; i++) {
        const Sym *c = &x->v[i];
        const Line *l;
        const char *e;
        size_t y, k;
        int depth = 0, started = 0, want = 1, cmt = 0;

        if (c->kind != RULE_CLASS || c->y0 >= b->nlines)
            continue;
        l = &b->lines[c->y0];
        if (!(e = strstr_len(l->s, l->len, "enum ")) || !strstr_len(e, l->len - (size_t)(e - l->s), c->name))
            continue;
        k = (size_t)(e - l->s);
        for (y = c->y0; y < b->nlines && y <= c->y1; y++, k = 0) {
            const char *s = b->lines[y].s;
            size_t len = b->lines[y].len;

            for (; k < len; k++) {
                char ch = s[k];

                if (cmt) {
                    if (ch == '*' && k + 1 < len && s[k + 1] == '/')
                        cmt = 0, k++;
                    continue;
                }
                if (ch == '/' && k + 1 < len && s[k + 1] == '/')
                    break;
                if (ch == '/' && k + 1 < len && s[k + 1] == '*') {
                    cmt = 1;
                    k++;
                    continue;
                }
                if (!started) {
                    started = ch == '{';
                    continue;
                }
                if (ch == '(' || ch == '{')
                    depth++;
                else if (ch == ')' || (ch == '}' && depth > 0))
                    depth--;
                else if (depth == 0 && (ch == ';' || ch == '}'))
                    goto done;
                else if (depth == 0 && ch == ',')
                    want = 1;
                else if (depth == 0 && ch == '@') {
                    while (k + 1 < len && is_idc((unsigned char)s[k + 1]))
                        k++;            /* an annotation */
                } else if (depth == 0 && want && is_idc((unsigned char)ch) && !isdigit((unsigned char)ch)) {
                    size_t st = k;
                    char nm[PM_NAME];

                    while (k + 1 < len && is_idc((unsigned char)s[k + 1]))
                        k++;
                    put(nm, sizeof nm, s + st, k + 1 - st);
                    ix_add(x, RULE_CONST, nm, "", c->name, (long)i, y);
                    want = 0;
                }
            }
        }
done:
        ;
    }
}

SymIndex *sym_build(const Buffer *b, Syntax *syn)
{
    SymIndex *x = xmalloc(sizeof *x);
    Build B;
    size_t y, i, clscap = 0;
    uint16_t st = 0;
    uint8_t *cls = NULL;

    memset(x, 0, sizeof *x);
    memset(&B, 0, sizeof B);
    B.x = x;
    B.b = b;
    B.r = syn_rules(syn, &B.nr);
    for (i = 0; i < B.nr; i++)
        if (B.r[i].kind == RULE_DOC)
            B.has_doc = 1;
    B.indent = syn_indent_scope(syn);
    B.data = syn && strcmp(syn_name(syn), "JSON") == 0;
    B.pend = -1;
    B.nf = 1;
    B.fr[0].kind = F_GLOBAL;
    B.fr[0].owner = -1;
    B.fr[0].indent = -1;
    if (B.nr > 0) {
        for (y = 0; y < b->nlines; y++) {
            const Line *l = &b->lines[y];

            if (l->len + 1 > clscap) {
                clscap = l->len + 64;
                cls = xrealloc(cls, clscap);
            }
            st = syn_line(syn, st, l->s, l->len, cls);
            if (B.has_doc && l->len && memchr(l->s, '@', l->len))
                scan_doc(&B, y, l->s, l->len, cls);
            if (B.indent)
                scan_indent(&B, y, l->s, l->len, cls);
            else
                scan_braces(&B, y, l->s, l->len, cls);
        }
    }
    free(cls);
    resolve_recv(x);
    for (i = 0; i < x->n; i++)
        if (x->v[i].y1 == (size_t)-1)
            x->v[i].y1 = B.indent ? B.last_code : b->nlines;
    if (B.has_doc) {
        resolve_aliases(x, b, B.r, B.nr);
        facade_targets(x, b);
    }
    if (B.nr > 0 && (strcmp(syn_name(syn), "Java") == 0 || strcmp(syn_name(syn), "C#") == 0))
        java_enums(x, b);
    x->gen = b->gen;
    return x;
}

/* ---- cache -------------------------------------------------------------- */

enum { LIB_PHP, LIB_C, LIB_CPP, LIB_PY, LIB_JS, LIB_GO, LIB_RUST, LIB_JAVA, LIB_CS, LIB_N };
static const char *const lib_ids[LIB_N] = { "php", "c", "cpp", "py", "js", "go", "rust", "java", "cs" };

#define CACHE_MAX 48
#define SET_MAX 40
#define OPEN_MAX 8
#define INC_DEPTH 3
#define FILE_MAX_BYTES (2L * 1024 * 1024)
#define PROJECT_FILES_MAX 40000

struct SymCache {
    SymIndex **v;
    size_t n;
    unsigned long tick;
    unsigned long pin;              /* indexes used since this tick belong to the Env being built */
    char **files;
    size_t nfiles;
    int files_done;
    char **al_name, **al_qual;      /* class aliases of config/app.php (Laravel facades) */
    size_t nal;
    int al_done;
    char **ps_prefix, **ps_dir;     /* Composer's PSR-4 map: namespace prefix -> directory */
    size_t nps;
    int ps_done;
    char **cls;                     /* qualified names of the project's classes */
    size_t ncls, clscap;
    int cls_done;
    int cl_phase;                   /* load_classes: 0 start, 1 classmap, 2 PSR-4 directories */
    FILE *cl_file;                  /* the classmap being read */
    size_t cl_opt, cl_i;            /* its entries; the PSR-4 directory being walked */
    FScan *cl_fs;
    FScan *files_fs;                /* the walk that fills files */
    long long deadline_us;             /* scans stop here (0: no limit) */
    int busy;                       /* a scan was cut short since sym_budget */
    char root[PATH_MAX];            /* the project (where vendor/ or composer.json is); "" = cwd */
    StdLib *lib[LIB_N];
    int lib_tried[LIB_N];
    struct Hdr *hdr;                /* C: the headers of the project and their top-level names */
    size_t nhdr;
    size_t *hix, hixcap;            /* hdr by path: open addressing, slots hold index + 1 */
    size_t hdrcap;
    char gdir[PATH_MAX];            /* Go: the folder whose files of the same package are in gsib */
    char gpkg[PM_NAME];
    char **gsib;
    size_t ngsib;
    long gtime;
    char groot[PATH_MAX];           /* Go: the folder of go.mod, its module, its packages */
    char gmod[PM_PATH];
    struct GoPkg { char name[PM_NAME]; char *dir; } *gpk;
    size_t ngpk;
    long gptime;
    struct JMod { char *dir, *name, *parent, *deps, *tdeps; int ok, gradle; } *jm;  /* Java: the build's modules */
    size_t njm;
    int jm_done;
    struct CsProj { char *dir, *refs, *usings; int implicit, ok; } *csp;  /* C#: the .csproj files */
    size_t ncsp;
    int cs_done;
    char *cs_glob;                  /* C#: the global usings of the project (" A B ") */
};

/* A header of the project, kept while its modification time is the same: only what a file that
 * includes it can use (functions, types, macros, variables at the top level). */
typedef struct {
    char *name, *sig, *ret;
    int kind;
    int def;                        /* JS/TS: the default export of the module */
    char *ns;                       /* PHP: the namespace it is declared in (NULL: global) */
} HSym;

struct Hdr {
    char *path;                     /* real path */
    long mtime, size, checked;
    HSym *v;
    size_t n;
};

SymCache *sym_cache_new(void)
{
    SymCache *c = xmalloc(sizeof *c);

    memset(c, 0, sizeof *c);
    return c;
}

/* What was read from the project (file list, aliases, PSR-4 map, class names). */
static void free_project(SymCache *c)
{
    size_t i;

    for (i = 0; i < c->nfiles; i++)
        free(c->files[i]);
    for (i = 0; i < c->nal; i++) {
        free(c->al_name[i]);
        free(c->al_qual[i]);
    }
    for (i = 0; i < c->nps; i++) {
        free(c->ps_prefix[i]);
        free(c->ps_dir[i]);
    }
    for (i = 0; i < c->ncls; i++)
        free(c->cls[i]);
    for (i = 0; i < c->nhdr; i++) {
        size_t k;

        for (k = 0; k < c->hdr[i].n; k++) {
            free(c->hdr[i].v[k].name);
            free(c->hdr[i].v[k].sig);
            free(c->hdr[i].v[k].ret);
            free(c->hdr[i].v[k].ns);
        }
        free(c->hdr[i].v);
        free(c->hdr[i].path);
    }
    free(c->hdr);
    c->hdr = NULL;
    c->nhdr = 0;
    free(c->hix);
    c->hix = NULL;
    c->hixcap = c->hdrcap = 0;
    for (i = 0; i < c->njm; i++) {
        free(c->jm[i].dir);
        free(c->jm[i].name);
        free(c->jm[i].parent);
        free(c->jm[i].deps);
        free(c->jm[i].tdeps);
    }
    free(c->jm);
    c->jm = NULL;
    c->njm = 0;
    c->jm_done = 0;
    for (i = 0; i < c->ncsp; i++) {
        free(c->csp[i].dir);
        free(c->csp[i].refs);
        free(c->csp[i].usings);
    }
    free(c->csp);
    free(c->cs_glob);
    c->csp = NULL;
    c->cs_glob = NULL;
    c->ncsp = 0;
    c->cs_done = 0;
    files_scan_free(c->files_fs);
    files_scan_free(c->cl_fs);
    if (c->cl_file)
        fclose(c->cl_file);
    c->files_fs = c->cl_fs = NULL;
    c->cl_file = NULL;
    c->cl_phase = 0;
    c->cl_opt = c->cl_i = 0;
    free(c->files);
    free(c->al_name);
    free(c->al_qual);
    free(c->ps_prefix);
    free(c->ps_dir);
    free(c->cls);
    c->files = NULL;
    c->al_name = c->al_qual = c->ps_prefix = c->ps_dir = c->cls = NULL;
    c->nfiles = c->nal = c->nps = c->ncls = c->clscap = 0;
    c->files_done = c->al_done = c->ps_done = c->cls_done = 0;
}

/* The project of the file at key: the nearest directory above it with Composer's vendor/ or a
 * composer.json, else the one with .git, so that the lookups work whatever directory the editor
 * was started in. */
static void set_root(SymCache *c, const char *key)
{
    char dir[PATH_MAX], probe_path[PATH_MAX + 40];
    char *sl;
    struct stat st;
    char found[PATH_MAX];

    found[0] = '\0';
    if (key && sys_is_abs(key)) {
        snprintf(dir, sizeof dir, "%s", key);
        /* the folder with Composer's vendor/, however high: a package inside the project may
         * have a composer.json of its own (October's modules/backend) */
        while ((sl = strrchr(dir, '/')) != NULL) {
            *sl = '\0';
            snprintf(probe_path, sizeof probe_path, "%s/vendor/composer/autoload_psr4.php", dir);
            if (stat(probe_path, &st) == 0) {
                snprintf(found, sizeof found, "%s", dir);
                break;
            }
            if (dir[0] == '\0')
                break;
        }
        /* else the nearest composer.json (a project not installed yet) */
        if (!found[0]) {
            snprintf(dir, sizeof dir, "%s", key);
            while ((sl = strrchr(dir, '/')) != NULL) {
                *sl = '\0';
                snprintf(probe_path, sizeof probe_path, "%s/composer.json", dir);
                if (stat(probe_path, &st) == 0) {
                    snprintf(found, sizeof found, "%s", dir);
                    break;
                }
                if (dir[0] == '\0')
                    break;
            }
        }
        /* no Composer: the folder of the Git repository (a C project, for its headers) */
        if (!found[0]) {
            snprintf(dir, sizeof dir, "%s", key);
            while ((sl = strrchr(dir, '/')) != NULL) {
                *sl = '\0';
                snprintf(probe_path, sizeof probe_path, "%s/.git", dir);
                if (stat(probe_path, &st) == 0) {
                    snprintf(found, sizeof found, "%s", dir);
                    break;
                }
                if (dir[0] == '\0')
                    break;
            }
        }
        /* no repository: the folder of a Java build (settings.gradle or the outermost pom.xml
         * or build.gradle: a multi-module project has one in each module) */
        if (!found[0]) {
            static const char *const marks[] = { "settings.gradle", "settings.gradle.kts", "pom.xml",
                                                 "build.gradle", "build.gradle.kts" };

            snprintf(dir, sizeof dir, "%s", key);
            while ((sl = strrchr(dir, '/')) != NULL) {
                size_t m;

                *sl = '\0';
                for (m = 0; m < sizeof marks / sizeof marks[0]; m++) {
                    snprintf(probe_path, sizeof probe_path, "%s/%s", dir, marks[m]);
                    if (stat(probe_path, &st) == 0) {
                        snprintf(found, sizeof found, "%s", dir);
                        break;
                    }
                }
                if (dir[0] == '\0')
                    break;
            }
        }
        /* no repository nor build: the folder of a .NET solution (.sln), else of a .csproj */
        if (!found[0]) {
            int pass;

            for (pass = 0; pass < 2 && !found[0]; pass++) {
                snprintf(dir, sizeof dir, "%s", key);
                while (!found[0] && (sl = strrchr(dir, '/')) != NULL) {
                    DIR *d;
                    struct dirent *de;

                    *sl = '\0';
                    if ((d = opendir(dir[0] ? dir : "/")) != NULL) {
                        while ((de = readdir(d)) != NULL) {
                            size_t n = strlen(de->d_name);

                            if ((pass == 0 && n > 4 && strcmp(de->d_name + n - 4, ".sln") == 0) ||
                                (pass == 1 && n > 7 && strcmp(de->d_name + n - 7, ".csproj") == 0)) {
                                snprintf(found, sizeof found, "%s", dir);
                                break;
                            }
                        }
                        closedir(d);
                    }
                    if (dir[0] == '\0')
                        break;
                }
            }
        }
    }
    if (strcmp(found, c->root) == 0)
        return;
    free_project(c);
    memcpy(c->root, found, strlen(found) + 1);
}

/* rel (relative to the project) as a path usable from the working directory. */
static void rooted(const SymCache *c, char *out, size_t n, const char *rel)
{
    size_t rl = strlen(c->root), l = strlen(rel);

    if (rl + 1 + l + 1 > n) {
        out[0] = '\0';
        return;
    }
    if (rl) {
        memcpy(out, c->root, rl);
        out[rl++] = '/';
    }
    memcpy(out + rl, rel, l + 1);
}

void sym_cache_free(SymCache *c)
{
    size_t i;

    if (!c)
        return;
    for (i = 0; i < c->ngsib; i++)
        free(c->gsib[i]);
    free(c->gsib);
    for (i = 0; i < c->ngpk; i++)
        free(c->gpk[i].dir);
    free(c->gpk);
    for (i = 0; i < c->n; i++)
        sym_index_free(c->v[i]);
    free_project(c);
    for (i = 0; i < LIB_N; i++)
        std_close(c->lib[i]);
    free(c->v);
    free(c);
}

void sym_budget(SymCache *c, long ms)
{
    c->busy = 0;
    c->deadline_us = ms > 0 ? mono_us() + ms * 1000L : 0;
}

int sym_busy(const SymCache *c)
{
    return c->busy;
}

/* Microseconds a scan may still run: 0 for no limit, -1 when the time is up. */
static long scan_left(const SymCache *c)
{
    long l;

    if (!c->deadline_us)
        return 0;
    l = c->deadline_us - mono_us();
    return l > 0 ? l : -1;
}

/* Keeps x; when the cache is full, the index of a file read from disk that was used least
 * recently goes. Never one of an open document, nor one the Env being built holds (used since
 * c->pin): with none left to drop, the cache grows for this build. */
static void cache_put(SymCache *c, SymIndex *x)
{
    size_t i, victim = (size_t)-1;

    if (c->n >= CACHE_MAX) {
        unsigned long best = (unsigned long)-1;

        for (i = 0; i < c->n; i++)
            if (!c->v[i]->buf && c->v[i]->used < c->pin && c->v[i]->used < best) {
                best = c->v[i]->used;
                victim = i;
            }
        if (victim != (size_t)-1) {
            sym_index_free(c->v[victim]);
            c->v[victim] = x;
            return;
        }
    }
    c->v = xrealloc(c->v, (c->n + 1) * sizeof *c->v);
    c->v[c->n++] = x;
}

static void carry_resolved(SymIndex *nx, const SymIndex *old)
{
    size_t i, k;

    if (!old || !old->incp)
        return;
    nx->incp = xmalloc((nx->ninc ? nx->ninc : 1) * sizeof *nx->incp);
    memset(nx->incp, 0, (nx->ninc ? nx->ninc : 1) * sizeof *nx->incp);
    nx->resolved = 1;
    for (i = 0; i < nx->ninc; i++) {
        for (k = 0; k < old->ninc; k++)
            if (strcmp(nx->inc[i], old->inc[k]) == 0) {
                nx->incp[i] = old->incp[k] ? xstrdup(old->incp[k]) : NULL;
                break;
            }
        if (k == old->ninc)
            nx->resolved = 0;
    }
}

/* The index of an open document, rebuilt when its text changed (not on every keystroke of a
 * big file: a rebuild is allowed once it is 20 times cheaper than the time since the last). */
static SymIndex *index_of_doc(SymCache *c, Doc *d)
{
    SymIndex *x = NULL, *nx;
    size_t i;
    long long t = mono_us();

    for (i = 0; i < c->n; i++)
        if (c->v[i]->buf == &d->buf) {
            x = c->v[i];
            break;
        }
    if (x && (x->gen == d->buf.gen || (x->built_us >= 3000 && t - x->last_us < 20 * x->built_us))) {
        x->used = ++c->tick;
        return x;
    }
    nx = sym_build(&d->buf, d->syn);
    nx->buf = &d->buf;
    nx->built_us = mono_us() - t;
    nx->last_us = mono_us();
    nx->used = ++c->tick;
    if (x) {
        nx->key = x->key;
        x->key = NULL;
        carry_resolved(nx, x);
        for (i = 0; i < c->n; i++)
            if (c->v[i] == x)
                c->v[i] = nx;
        sym_index_free(x);
    } else {
        char *rp = d->buf.path ? sys_realpath(d->buf.path, NULL) : NULL;

        nx->key = rp;
        cache_put(c, nx);
    }
    return nx;
}

/* A file read from disk, kept while its modification time is the same. */
static SymIndex *index_of_path(SymCache *c, const char *real)
{
    SymIndex *x = NULL, *nx;
    struct stat st;
    Buffer b;
    char err[128];
    size_t i;
    long now = (long)time(NULL);

    for (i = 0; i < c->n; i++)
        if (c->v[i]->key && strcmp(c->v[i]->key, real) == 0) {
            x = c->v[i];
            break;
        }
    if (x && (x->buf || now - x->checked < 2)) {
        x->used = ++c->tick;
        return x;
    }
    if (stat(real, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size > FILE_MAX_BYTES)
        return x;
    if (x && x->mtime == (long)st.st_mtime && x->size == (long)st.st_size) {
        x->checked = now;
        x->used = ++c->tick;
        return x;
    }
    buf_init(&b);
    if (buf_load(&b, real, err, sizeof err) != 0) {
        buf_free(&b);
        return x;
    }
    {
        Syntax *syn = syn_detect(&b);        /* a fresh one: it is ours to free */

        nx = sym_build(&b, syn);
        syn_free(syn);
    }
    buf_free(&b);
    nx->key = xstrdup(real);
    nx->mtime = (long)st.st_mtime;
    nx->size = (long)st.st_size;
    nx->checked = now;
    nx->used = ++c->tick;
    if (x) {
        carry_resolved(nx, x);
        for (i = 0; i < c->n; i++)
            if (c->v[i] == x)
                c->v[i] = nx;
        sym_index_free(x);
    } else {
        cache_put(c, nx);
    }
    return nx;
}

/* ---- includes ----------------------------------------------------------- */

static const char *ext_of(const char *path)
{
    const char *dot = path ? strrchr(path, '.') : NULL;
    const char *slash = path ? strrchr(path, '/') : NULL;

    return dot && (!slash || dot > slash) ? dot + 1 : "";
}

static void collect_file(const char *rel, void *ctx)
{
    SymCache *c = ctx;

    if (c->nfiles >= PROJECT_FILES_MAX)
        return;
    c->files = xrealloc(c->files, (c->nfiles + 1) * sizeof *c->files);
    c->files[c->nfiles++] = xstrdup(rel);
}

/* The files of the project (without vendor/). The walk goes on a little at each call: 0 while it
 * is not over (c->busy is set), 1 when c->files is complete. */
static int ensure_files(SymCache *c)
{
    static const char *const prune[] = { "vendor", NULL };
    long left;

    if (c->files_done)
        return 1;
    /* vendor is Composer's business (its map); walking it can take seconds */
    /* past the deadline still one step: on a slow machine the work before it can take the
     * whole budget, and the walk would never move */
    left = scan_left(c);
    if (left < 0)
        left = 1;
    if (!c->files_fs) {
        char top[PATH_MAX];

        rooted(c, top, sizeof top, ".");
        c->files_fs = files_scan_begin(top, prune);
    }
    if (!files_scan_step(c->files_fs, collect_file, c, left)) {
        c->busy = 1;
        return 0;
    }
    files_scan_free(c->files_fs);
    c->files_fs = NULL;
    c->files_done = 1;
    return 1;
}

/* The last segment of a qualified name (A\\B\\Foo, A::Foo). */
static const char *last_segment(const char *q)
{
    const char *p, *r = q;

    for (p = q; *p; p++)
        if (*p == '\\' || *p == ':' || *p == '.')
            r = p + 1;
    return r;
}

/* How many trailing directories of path (before base) match the namespace of qual, ignoring
 * case: Illuminate\\Support\\Facades\\Route against .../Illuminate/Support/Facades/Route.php. */
static int ns_score(const char *path, const char *base, const char *qual)
{
    const char *seg[16];
    size_t len[16], n = 0, k;
    const char *p = qual, *name = last_segment(qual), *st = qual;
    int score = 0;
    const char *pe = base;

    for (; p < name && n < 16; p++)
        if (*p == '\\' || *p == ':' || *p == '.') {
            if (p > st) {
                seg[n] = st;
                len[n++] = (size_t)(p - st);
            }
            st = p + 1;
        }
    while (n > 0 && pe > path) {
        const char *ps = pe - 1;                /* pe is just after a '/' */
        size_t dl;

        while (ps > path && ps[-1] != '/')
            ps--;
        dl = (size_t)(pe - 1 - ps);
        n--;
        if (dl != len[n])
            break;
        for (k = 0; k < dl; k++)
            if (tolower((unsigned char)ps[k]) != tolower((unsigned char)seg[n][k]))
                return score;
        score++;
        pe = ps;
    }
    return score;
}

/* Composer's vendor/composer/autoload_psr4.php: 'App\\' => array($baseDir . '/app'), read once. */
static void load_psr4(SymCache *c)
{
    FILE *f;
    char line[1024];

    if (c->ps_done)
        return;
    c->ps_done = 1;
    rooted(c, line, sizeof line, "vendor/composer/autoload_psr4.php");
    f = fopen(line, "r");
    if (!f)
        return;
    while (fgets(line, sizeof line, f)) {
        char *p = line, *q, prefix[PM_PATH];
        size_t n = 0;

        while (*p == ' ' || *p == '\t')
            p++;
        if (*p != '\'')
            continue;
        for (p++; *p && *p != '\'' && n + 1 < sizeof prefix; p++) {
            if (*p == '\\' && p[1] == '\\')
                p++;                    /* written doubled in PHP source */
            prefix[n++] = *p;
        }
        prefix[n] = '\0';
        if (*p != '\'')
            continue;
        for (q = strstr(p, "=>"); q && *q; ) {
            char *a = strstr(q, "Dir . '"), *b;
            char dir[PATH_MAX];

            if (!a)
                break;
            b = strchr(a + 7, '\'');
            if (!b)
                break;
            /* $vendorDir or $baseDir */
            if (a >= line + 6 && memcmp(a - 6, "vendor", 6) == 0)
                snprintf(dir, sizeof dir, "vendor%.*s", (int)(b - a - 7), a + 7);
            else
                snprintf(dir, sizeof dir, ".%.*s", (int)(b - a - 7), a + 7);
            c->ps_prefix = xrealloc(c->ps_prefix, (c->nps + 1) * sizeof *c->ps_prefix);
            c->ps_dir = xrealloc(c->ps_dir, (c->nps + 1) * sizeof *c->ps_dir);
            c->ps_prefix[c->nps] = xstrdup(prefix);
            c->ps_dir[c->nps++] = xstrdup(dir);
            q = b + 1;
        }
    }
    fclose(f);
}

/* The file of a namespaced class by the PSR-4 map: every matching prefix is tried, the longest
 * first (as Composer does). */
static char *psr4_file(SymCache *c, const char *qual)
{
    size_t i, last = (size_t)-1;

    load_psr4(c);
    for (;;) {
        size_t best = (size_t)-1, bl = 0;

        for (i = 0; i < c->nps; i++) {
            size_t pl = strlen(c->ps_prefix[i]);

            if (pl <= strlen(qual) && strncmp(c->ps_prefix[i], qual, pl) == 0 &&
                (last == (size_t)-1 || pl < last) && (best == (size_t)-1 || pl > bl)) {
                best = i;
                bl = pl;
            }
        }
        if (best == (size_t)-1)
            return NULL;
        for (i = 0; i < c->nps; i++) {
            char path[PATH_MAX], *r;
            struct stat st;
            size_t k, n;

            if (strlen(c->ps_prefix[i]) != bl || strcmp(c->ps_prefix[i], c->ps_prefix[best]) != 0)
                continue;
            rooted(c, path, sizeof path, c->ps_dir[i]);
            n = strlen(path);
            path[n++] = '/';
            for (k = bl; qual[k] && n + 5 < sizeof path; k++)
                path[n++] = qual[k] == '\\' ? '/' : qual[k];
            memcpy(path + n, ".php", 5);
            if (stat(path, &st) == 0 && S_ISREG(st.st_mode) &&
                (r = sys_realpath(path, NULL)) != NULL)
                return r;
        }
        last = bl;
    }
}

/* A\\B\\Support\\Name that is not there: the PSR-4 folder of its namespace's parent is looked
 * through one level for Name.php (a doc comment that names the wrong namespace). */
static char *psr4_sibling(SymCache *c, const char *qual)
{
    const char *name = last_segment(qual);
    char parent[PM_PATH], probe_q[PM_PATH * 2], *sl, *f = NULL;
    size_t pl;

    pl = (size_t)(name - qual);
    if (pl < 2 || pl >= sizeof parent)
        return NULL;
    memcpy(parent, qual, pl - 1);           /* A\\B\\Support */
    parent[pl - 1] = '\0';
    sl = strrchr(parent, '\\');
    if (!sl)
        return NULL;
    *sl = '\0';                             /* A\\B */
    {
        /* the folder of A\\B, from the PSR-4 prefix that covers it */
        char dir[PATH_MAX];
        DIR *d;
        struct dirent *de;
        size_t i;

        load_psr4(c);
        for (i = 0; i < c->nps && !f; i++) {
            size_t ql = strlen(c->ps_prefix[i]), k, n;

            snprintf(probe_q, sizeof probe_q, "%s\\", parent);
            if (ql > strlen(probe_q) || strncmp(c->ps_prefix[i], probe_q, ql) != 0)
                continue;
            rooted(c, dir, sizeof dir, c->ps_dir[i]);
            n = strlen(dir);
            for (k = ql; probe_q[k] && n + 2 < sizeof dir; k++)
                dir[n++] = probe_q[k] == '\\' ? '/' : probe_q[k];
            dir[n] = '\0';
            if (!(d = opendir(dir)))
                continue;
            while (!f && (de = readdir(d)) != NULL) {
                char path[PATH_MAX + 600];
                struct stat st;

                if (de->d_name[0] == '.')
                    continue;
                snprintf(path, sizeof path, "%s/%s/%s.php", dir, de->d_name, name);
                if (stat(path, &st) == 0 && S_ISREG(st.st_mode))
                    f = sys_realpath(path, NULL);
            }
            closedir(d);
        }
        return f;
    }
}

/* A project file called Name.<ext>, for a class mentioned by name (PHP `use`): when qual has
 * a namespace, the file whose directories best match it. */
static char *find_class_file(SymCache *c, const char *qual, const char *ext)
{
    size_t i, el = strlen(ext);
    const char *name = last_segment(qual);
    size_t nl = strlen(name);
    long best = -1;
    int best_score = -1;

    if (strcmp(ext, "php") == 0 && strchr(qual, '\\')) {
        char *f = psr4_file(c, qual);

        if (f)
            return f;
    }
    if (!ensure_files(c))
        return NULL;
    for (i = 0; i < c->nfiles; i++) {
        const char *f = c->files[i], *base = strrchr(f, '/');
        size_t bl;
        int sc;

        base = base ? base + 1 : f;
        bl = strlen(base);
        if (!(bl == nl + 1 + el && memcmp(base, name, nl) == 0 && base[nl] == '.' &&
              memcmp(base + nl + 1, ext, el) == 0))
            continue;
        sc = ns_score(f, base, qual);
        if (sc > best_score) {
            best_score = sc;
            best = (long)i;
        }
    }
    if (best < 0)
        return strcmp(ext, "php") == 0 && strchr(qual, '\\') ? psr4_sibling(c, qual) : NULL;
    {
        char path[PATH_MAX];

        rooted(c, path, sizeof path, c->files[best]);
        return sys_realpath(path, NULL);
    }
}

static char *probe(const char *dir, const char *spec, const char *ext)
{
    static const char *const web[] = { "", ".ts", ".tsx", ".js", ".jsx", ".mjs", "/index.ts",
                                       "/index.js", NULL };
    static const char *const py[] = { "", ".py", "/__init__.py", NULL };
    static const char *const php[] = { "", ".php", NULL };
    static const char *const plain[] = { "", NULL };
    const char *const *sfx = plain;
    const char *pre[4];
    size_t a, b, np = 0;
    char path[PATH_MAX];

    if (strcmp(ext, "py") == 0)
        sfx = py;
    else if (strcmp(ext, "php") == 0 || strcmp(ext, "phtml") == 0)
        sfx = php;
    else if (strncmp(ext, "js", 2) == 0 || strncmp(ext, "ts", 2) == 0 || strcmp(ext, "mjs") == 0 ||
             strcmp(ext, "cjs") == 0 || strcmp(ext, "mts") == 0)
        sfx = web;
    pre[np++] = dir;
    pre[np++] = ".";
    if (strcmp(ext, "h") == 0 || strcmp(ext, "c") == 0 || strncmp(ext, "c", 1) == 0 ||
        strncmp(ext, "h", 1) == 0) {
        pre[np++] = "include";
    }
    for (a = 0; a < np; a++)
        for (b = 0; sfx[b]; b++) {
            struct stat st;

            if (snprintf(path, sizeof path, "%s%s%s%s", pre[a], spec[0] == '/' ? "" : "/", spec,
                         sfx[b]) >= (int)sizeof path)
                continue;
            if (stat(path, &st) == 0 && S_ISREG(st.st_mode))
                return sys_realpath(path, NULL);
        }
    return NULL;
}

static void resolve_includes(SymIndex *x)
{
    size_t i;
    char dir[PATH_MAX];
    const char *ext;

    if (x->resolved)
        return;
    if (!x->incp) {
        x->incp = xmalloc((x->ninc ? x->ninc : 1) * sizeof *x->incp);
        memset(x->incp, 0, (x->ninc ? x->ninc : 1) * sizeof *x->incp);
    }
    ext = ext_of(x->key);
    strcpy(dir, ".");
    if (x->key) {
        char *sl;

        snprintf(dir, sizeof dir, "%s", x->key);
        sl = strrchr(dir, '/');
        if (sl)
            *sl = '\0';
    }
    for (i = 0; i < x->ninc; i++) {
        if (x->incp[i])
            continue;
        if (x->inc[i][0] != ':')
            x->incp[i] = probe(dir, x->inc[i], ext);
    }
    x->resolved = 1;
}

/* ---- the world visible from a document ---------------------------------- */

typedef struct {
    SymIndex *v[SET_MAX];
    int depth[SET_MAX];
    size_t n;
    StdLib *lib[2];
    size_t nlib;
    const Doc *cur;             /* for the aliases written in it */
    SymCache *c;
} Env;

static void env_add(Env *e, SymIndex *x, int depth)
{
    size_t i;

    if (!x || e->n >= SET_MAX)
        return;
    if (e->c)
        x->used = ++e->c->tick;         /* held by this Env: not to be dropped while it is built */
    for (i = 0; i < e->n; i++)
        if (e->v[i] == x || (x->key && e->v[i]->key && strcmp(x->key, e->v[i]->key) == 0))
            return;
    e->v[e->n] = x;
    e->depth[e->n++] = depth;
}

static StdLib *lib_get(SymCache *c, int id)
{
    if (!c->lib_tried[id]) {
        c->lib_tried[id] = 1;
        c->lib[id] = std_open(lib_ids[id]);
    }
    return c->lib[id];
}

int sym_is_cxx(const Doc *d)
{
    static const char *const cxx[] = { "cc", "cpp", "cxx", "hpp", "hh", "hxx", "c++", NULL };
    const char *ext = ext_of(d->buf.path);
    size_t i, y;

    for (i = 0; cxx[i]; i++)
        if (strcmp(ext, cxx[i]) == 0)
            return 1;
    if (strcmp(ext, "c") == 0)
        return 0;
    for (y = 0; y < d->buf.nlines && y < 200; y++) {
        const Line *l = &d->buf.lines[y];
        size_t k;

        for (k = 0; k + 5 < l->len; k++)
            if (l->s[k] == 's' && memcmp(l->s + k, "std::", 5) == 0)
                return 1;
        if (l->len > 9 && memcmp(l->s, "namespace", 9) == 0)
            return 1;
        if (l->len > 8 && memcmp(l->s, "template", 8) == 0)
            return 1;
    }
    return 0;
}

static int env_has_class(const Env *e, const char *name);

/* Adds the files included by e->v[k]. A class mentioned by name (PHP `use`, `new`) is looked
 * for in the project only when nothing loaded so far defines it. */
static void load_aliases(SymCache *c);

/* The file itself defines a class of that name: Facades\\Str forwarding to Support\\Str. */
static int ix_defines(const SymIndex *x, const char *name)
{
    size_t i;

    for (i = 0; i < x->n; i++)
        if (x->v[i].kind == RULE_CLASS && strcmp(x->v[i].name, name) == 0)
            return 1;
    return 0;
}

static int ix_is_facade(const SymIndex *x)
{
    size_t i;

    for (i = 0; i < x->n; i++)
        if (x->v[i].kind == RULE_VAR && !x->v[i].name[0] && strcmp(x->v[i].sig, "@see") == 0)
            return 1;
    return 0;
}

static void env_includes(SymCache *c, Env *e, size_t k)
{
    SymIndex *x = e->v[k];
    size_t j;

    resolve_includes(x);
    for (j = 0; j < x->ninc; j++) {
        /* a class by name only is skipped when one of that name is there; a qualified one is
         * looked up (another class may have the same last segment) */
        if (x->inc[j][0] == ':' && !x->incp[j] &&
            (strchr(x->inc[j] + 1, '\\') || !env_has_class(e, last_segment(x->inc[j] + 1)) ||
             ix_defines(x, last_segment(x->inc[j] + 1)))) {
            const char *want = x->inc[j] + 1;
            char *f;

            /* use File; with no namespace is a global name: a Laravel alias first */
            if (!strchr(want, '\\') && strcmp(ext_of(x->key), "php") == 0) {
                size_t a;

                load_aliases(c);
                for (a = 0; a < c->nal; a++)
                    if (strcmp(c->al_name[a], want) == 0) {
                        want = c->al_qual[a];
                        break;
                    }
            }
            f = find_class_file(c, want, ext_of(x->key));
            if (!f && !c->files_done)
                continue;               /* the walk is not over: ask again next time */
            x->incp[j] = f ? f : xstrdup("");
        }
        if (x->incp[j] && x->incp[j][0]) {
            size_t before = e->n;

            env_add(e, index_of_path(c, x->incp[j]), e->depth[k] + 1);
            /* a facade: the classes it forwards to come right after it, before the set is full */
            if (e->n > before && e->depth[before] < INC_DEPTH && ix_is_facade(e->v[before]))
                env_includes(c, e, before);
        }
    }
}

/* The clause kw ("package ", "namespace ") of a file, read from its first lines; "" if none. */
static void file_clause(const char *path, const char *kw, char *out, size_t n)
{
    FILE *f = fopen(path, "r");
    char line[256];
    int k;
    size_t kl = strlen(kw);

    out[0] = '\0';
    if (!f)
        return;
    for (k = 0; k < 60 && fgets(line, sizeof line, f); k++)
        if (strncmp(line, kw, kl) == 0) {
            size_t e = kl;

            while (line[e] && (isalnum((unsigned char)line[e]) || line[e] == '_' || line[e] == '.'))
                e++;
            put(out, n, line + kl, e - kl);
            break;
        }
    fclose(f);
}

/* The package clause of a Go file ("main"), read from its first lines; "" if none. */
static void go_package(const char *path, char *out, size_t n)
{
    FILE *f = fopen(path, "r");
    char line[256];
    int k;

    out[0] = '\0';
    if (!f)
        return;
    for (k = 0; k < 60 && fgets(line, sizeof line, f); k++)
        if (strncmp(line, "package ", 8) == 0) {
            size_t e = 8;

            while (line[e] && (isalnum((unsigned char)line[e]) || line[e] == '_' || line[e] == '.'))
                e++;
            put(out, n, line + 8, e - 8);
            break;
        }
    fclose(f);
}

/* Go, Java and C#: the other files (.go, .java, .cs) of the folder of cur that belong to its
 * package or namespace (in Go tests only for a test file), read again after two seconds. */
static void go_siblings(SymCache *c, const Doc *cur, const char *ext)
{
    const char *kw = strcmp(ext, ".cs") == 0 ? "namespace " : "package ";
    char dir[PATH_MAX], pkg[PM_NAME], *sl;
    DIR *d;
    struct dirent *de;
    long now = (long)time(NULL);
    size_t i, cl;
    int test;

    if (!cur->buf.path || !sys_realpath(cur->buf.path, dir))
        return;
    cl = strlen(dir);
    test = cl > 8 && strcmp(dir + cl - 8, "_test.go") == 0;
    sl = strrchr(dir, '/');
    if (!sl)
        return;
    *sl = '\0';
    pkg[0] = '\0';
    for (i = 0; i < cur->buf.nlines && i < 60; i++) {
        const Line *l = &cur->buf.lines[i];

        size_t kl = strlen(kw);

        if (l->len > kl && strncmp(l->s, kw, kl) == 0) {
            size_t e = kl;

            while (e < l->len && (isalnum((unsigned char)l->s[e]) || l->s[e] == '_' || l->s[e] == '.'))
                e++;
            put(pkg, sizeof pkg, l->s + kl, e - kl);
            break;
        }
    }
    if (strcmp(dir, c->gdir) == 0 && strcmp(pkg, c->gpkg) == 0 && now - c->gtime < 2)
        return;
    for (i = 0; i < c->ngsib; i++)
        free(c->gsib[i]);
    c->ngsib = 0;
    snprintf(c->gdir, sizeof c->gdir, "%s", dir);
    snprintf(c->gpkg, sizeof c->gpkg, "%s", pkg);
    c->gtime = now;
    if (!pkg[0] || !(d = opendir(dir)))
        return;
    while ((de = readdir(d)) != NULL && c->ngsib < SET_MAX) {
        size_t n = strlen(de->d_name);
        char path[PATH_MAX + 260], other[PM_NAME];

        size_t el = strlen(ext);

        if (n <= el || strcmp(de->d_name + n - el, ext) != 0 || de->d_name[0] == '.')
            continue;
        if (!test && n > 8 && strcmp(de->d_name + n - 8, "_test.go") == 0)
            continue;
        snprintf(path, sizeof path, "%s/%s", dir, de->d_name);
        file_clause(path, kw, other, sizeof other);
        if (strcmp(other, pkg) != 0)
            continue;
        c->gsib = xrealloc(c->gsib, (c->ngsib + 1) * sizeof *c->gsib);
        c->gsib[c->ngsib++] = xstrdup(path);
    }
    closedir(d);
}

static int java_static_import(const Line *l, char *fq, size_t fn_, char *cls, size_t cn, char *mem, size_t mn);

static void env_build(SymCache *c, Doc *const *docs, size_t ndocs, Doc *cur, Env *e)
{
    size_t i, k, others = 0;
    const char *lang = syn_name(cur->syn);

    memset(e, 0, sizeof *e);
    e->cur = cur;
    e->c = c;
    c->pin = c->tick + 1;
    if (strcmp(lang, "PHP") == 0 || strcmp(lang, "PHP/HTML") == 0) {
        e->lib[e->nlib++] = lib_get(c, LIB_PHP);
    } else if (strcmp(lang, "Python") == 0) {
        e->lib[e->nlib++] = lib_get(c, LIB_PY);
    } else if (strcmp(lang, "JavaScript") == 0 || strcmp(lang, "TypeScript") == 0) {
        e->lib[e->nlib++] = lib_get(c, LIB_JS);
    } else if (strcmp(lang, "Go") == 0) {
        e->lib[e->nlib++] = lib_get(c, LIB_GO);
    } else if (strcmp(lang, "Rust") == 0) {
        e->lib[e->nlib++] = lib_get(c, LIB_RUST);
    } else if (strcmp(lang, "Java") == 0) {
        e->lib[e->nlib++] = lib_get(c, LIB_JAVA);
    } else if (strcmp(lang, "C#") == 0) {
        e->lib[e->nlib++] = lib_get(c, LIB_CS);
    } else if (strcmp(lang, "C") == 0) {
        if (sym_is_cxx(cur))
            e->lib[e->nlib++] = lib_get(c, LIB_CPP);
        e->lib[e->nlib++] = lib_get(c, LIB_C);
    }
    env_add(e, index_of_doc(c, cur), 0);
    set_root(c, e->v[0]->key);
    for (i = 0; i < ndocs && others < OPEN_MAX; i++)
        if (docs[i] != cur && docs[i]->syn == cur->syn && !docs[i]->scratch) {
            env_add(e, index_of_doc(c, docs[i]), 1);
            others++;
        }
    if (strcmp(lang, "Go") == 0 || strcmp(lang, "Java") == 0 || strcmp(lang, "C#") == 0) {
        /* one package is one folder: its other files are visible without an import */
        go_siblings(c, cur, lang[0] == 'G' ? ".go" : lang[0] == 'J' ? ".java" : ".cs");
        for (i = 0; i < c->ngsib; i++) {
            char *real = sys_realpath(c->gsib[i], NULL);

            if (real && (!e->v[0]->key || strcmp(real, e->v[0]->key) != 0))
                env_add(e, index_of_path(c, real), 1);
            free(real);
        }
    }
    if (strcmp(lang, "Java") == 0) {
        /* import static a.b.Cls.m: the class Cls is what to load */
        size_t y, lim = cur->buf.nlines < 300 ? cur->buf.nlines : 300;

        for (y = 0; y < lim; y++) {
            char fq[PM_PATH], cls[PM_NAME], mem[PM_NAME], *f;

            if (!java_static_import(&cur->buf.lines[y], fq, sizeof fq, cls, sizeof cls, mem, sizeof mem))
                continue;
            if ((f = find_class_file(c, fq, "java")) != NULL) {
                env_add(e, index_of_path(c, f), 1);
                free(f);
            }
        }
    }
    /* breadth first: the files included by the file, by those, up to INC_DEPTH levels */
    for (k = 0; k < e->n; k++)
        if (e->depth[k] < INC_DEPTH)
            env_includes(c, e, k);
}

typedef struct {
    SymFn fn;
    void *ctx;
    int member;
} StdCtx;

static void std_cb(void *ctx, const char *name, size_t nl, const char *params, size_t pl,
                   const char *ret, size_t rl, int kind)
{
    StdCtx *s = ctx;
    char n[PM_NAME], p[PM_PARAMS], r[PM_NAME];
    int k;

    put(n, sizeof n, name, nl);
    put(p, sizeof p, params, pl);
    put(r, sizeof r, ret, rl);
    switch (kind) {
    case STD_FUNC:
        k = s->member ? RULE_METHOD : RULE_FUNC;
        break;
    case STD_CONST:
        k = RULE_CONST;
        break;
    case STD_CLASS:
        k = RULE_CLASS;
        break;
    default:
        k = s->member ? RULE_PROP : RULE_VAR;
        break;
    }
    s->fn(s->ctx, n, k, p, r, 2);
}

/* Members of class cls from every index and library, then those of its base classes. */
static int members_of(const Env *e, const char *cls, SymFn fn, void *ctx, int depth, int pub)
{
    size_t i, j, ci;
    int found = 0;
    StdCtx sc;

    if (depth > 8 || !cls[0])
        return 0;
    for (i = 0; i < e->n; i++) {
        const SymIndex *x = e->v[i];

        for (ci = 0; ci < x->n; ci++) {
            const Sym *c = &x->v[ci];

            if (c->kind != RULE_CLASS || strcmp(c->name, cls) != 0)
                continue;
            found = 1;
            for (j = ci + 1; j < x->n; j++) {
                if (x->v[j].owner != (long)ci)
                    continue;
                if (x->v[j].name[0]) {
                    if (pub && x->v[j].hidden)
                        continue;
                    fn(ctx, x->v[j].name, x->v[j].kind, x->v[j].sig, x->v[j].ret, i == 0 ? 0 : 1);
                } else if (strcmp(x->v[j].sig, "@see") == 0 && strcmp(x->v[j].ret, cls) != 0)
                    members_of(e, x->v[j].ret, fn, ctx, depth + 1, 1);
            }
            if (c->ret[0]) {
                char base[PM_NAME];

                norm_type(c->ret, base, sizeof base);
                if (strcmp(base, cls) != 0)
                    members_of(e, base, fn, ctx, depth + 1, pub);
            }
        }
    }
    /* Go: methods written in another file than their type (resolve_recv) */
    for (i = 0; i < e->n; i++)
        for (j = 0; j < e->v[i]->n; j++) {
            const Sym *s = &e->v[i]->v[j];

            if (s->kind == RULE_METHOD && s->owner < 0 && s->ret[0] == '\x01' && strcmp(s->ret + 1, cls) == 0) {
                fn(ctx, s->name, s->kind, s->sig, "", i == 0 ? 0 : 1);
                found = 1;
            }
        }
    sc.fn = fn;
    sc.ctx = ctx;
    sc.member = 1;
    for (i = 0; i < e->nlib; i++)
        if (e->lib[i] && std_class(e->lib[i], cls, strlen(cls))) {
            found = 1;
            std_members(e->lib[i], cls, strlen(cls), std_cb, &sc);
        }
    return found;
}

static int env_members(const Env *e, const char *cls, SymFn fn, void *ctx, int depth)
{
    return members_of(e, cls, fn, ctx, depth, 0);
}

typedef struct {
    const char *name;
    int kind;
    char sig[PM_PARAMS], ret[PM_NAME];
    int found;
} FindCtx;

static void find_cb(void *ctx, const char *name, int kind, const char *sig, const char *ret,
                    int rank)
{
    FindCtx *f = ctx;

    (void)rank;
    if (f->found || strcmp(name, f->name) != 0)
        return;
    f->found = 1;
    f->kind = kind;
    put(f->sig, sizeof f->sig, sig, strlen(sig));
    put(f->ret, sizeof f->ret, ret, strlen(ret));
}

/* A function (global) named f->name: its signature and return type. */
static int env_func_find(const Env *e, FindCtx *f)
{
    size_t i, j;
    StdCtx sc;

    for (i = 0; i < e->n; i++)
        for (j = 0; j < e->v[i]->n; j++) {
            const Sym *s = &e->v[i]->v[j];

            if (s->kind == RULE_FUNC && s->owner < 0 && strcmp(s->name, f->name) == 0) {
                f->found = 1;
                f->kind = RULE_FUNC;
                put(f->sig, sizeof f->sig, s->sig, strlen(s->sig));
                put(f->ret, sizeof f->ret, s->ret, strlen(s->ret));
                return 1;
            }
        }
    sc.fn = find_cb;
    sc.ctx = f;
    sc.member = 0;
    for (i = 0; i < e->nlib; i++)
        if (e->lib[i])
            std_globals(e->lib[i], std_cb, &sc);
    return f->found && f->kind == RULE_FUNC;
}

/* A function (global) named name: its return type. */
static int env_function(const Env *e, const char *name, char *ret, size_t cap)
{
    FindCtx f;

    memset(&f, 0, sizeof f);
    f.name = name;
    if (!env_func_find(e, &f))
        return 0;
    put(ret, cap, f.ret, strlen(f.ret));
    return 1;
}

/* A global variable (a module-level one, or a library object such as document): its type. */
static int env_variable(const Env *e, const char *name, char *ret, size_t cap)
{
    size_t i, j;
    StdCtx sc;
    FindCtx f;

    for (i = 0; i < e->n; i++)
        for (j = 0; j < e->v[i]->n; j++) {
            const Sym *s = &e->v[i]->v[j];

            if (s->kind == RULE_VAR && s->owner < 0 && s->ret[0] && strcmp(s->name, name) == 0) {
                put(ret, cap, s->ret, strlen(s->ret));
                return 1;
            }
        }
    memset(&f, 0, sizeof f);
    f.name = name;
    sc.fn = find_cb;
    sc.ctx = &f;
    sc.member = 0;
    for (i = 0; i < e->nlib; i++)
        if (e->lib[i])
            std_globals(e->lib[i], std_cb, &sc);
    if (f.found && f.kind == RULE_VAR && f.ret[0]) {
        put(ret, cap, f.ret, strlen(f.ret));
        return 1;
    }
    return 0;
}

static int env_has_class(const Env *e, const char *name)
{
    size_t i, j;

    for (i = 0; i < e->n; i++)
        for (j = 0; j < e->v[i]->n; j++)
            if (e->v[i]->v[j].kind == RULE_CLASS && strcmp(e->v[i]->v[j].name, name) == 0)
                return 1;
    for (i = 0; i < e->nlib; i++)
        if (e->lib[i] && std_class(e->lib[i], name, strlen(name)))
            return 1;
    return 0;
}

/* ---- the object before a member operator -------------------------------- */

typedef struct {
    char name[PM_NAME];
    int call;                   /* followed by (...) */
    int dollar;                 /* written with a leading $ */
    int isnew;                  /* "new Name" */
    int index;                  /* followed by [...] */
} Seg;

#define SEG_MAX 8

static size_t sep_before(const char *seps, const char *s, size_t end, size_t *tok_len)
{
    size_t best = 0, i = 0;

    while (seps[i]) {
        size_t e = i;

        while (seps[e] && seps[e] != ' ')
            e++;
        if (e > i && e - i <= end && e - i > best && memcmp(s + end - (e - i), seps + i, e - i) == 0)
            best = e - i;
        i = seps[e] ? e + 1 : e;
    }
    *tok_len = best;
    return best ? end - best : (size_t)-1;
}

/* Parses the expression that ends at `end` (right before an operator) into segments, last
 * first. Returns how many, 0 if it is not a chain we understand. */
static size_t chain_parse(const char *s, size_t end, const char *seps, Seg *out)
{
    size_t n = 0, pos = end;

    for (;;) {
        Seg *g;
        size_t e, tl, p2, op;

        if (n >= SEG_MAX)
            return 0;
        g = &out[n];
        memset(g, 0, sizeof *g);
        while (pos > 0 && is_blank(s[pos - 1]))
            pos--;
        while (pos > 0 && s[pos - 1] == ']') {
            int d = 0;

            while (pos > 0) {
                pos--;
                if (s[pos] == ']')
                    d++;
                else if (s[pos] == '[' && --d == 0)
                    break;
            }
            if (d != 0)
                return 0;
            g->index = 1;
            while (pos > 0 && is_blank(s[pos - 1]))
                pos--;
        }
        if (pos > 0 && s[pos - 1] == ')') {
            int d = 0;
            size_t q = pos, close = pos - 1;

            while (q > 0) {
                q--;
                if (s[q] == ')')
                    d++;
                else if (s[q] == '(' && --d == 0)
                    break;
            }
            if (d != 0)
                return 0;
            g->call = 1;
            pos = q;
            while (pos > 0 && is_blank(s[pos - 1]))
                pos--;
            if (pos == 0 || !is_idc((unsigned char)s[pos - 1])) {
                /* (new Foo) */
                PatMatch m;

                if (!pat_match("new %", s, close, q + 1, &m))
                    return 0;
                memcpy(g->name, m.type, strlen(m.type) + 1);
                g->isnew = 1;
                return n + 1;
            }
        }
        e = pos;
        while (pos > 0 && is_idc((unsigned char)s[pos - 1]))
            pos--;
        if (pos == e)
            return 0;
        put(g->name, sizeof g->name, s + pos, e - pos);
        if (pos > 0 && s[pos - 1] == '$') {
            g->dollar = 1;
            pos--;
        }
        n++;
        p2 = pos;
        while (p2 > 0 && is_blank(s[p2 - 1]))
            p2--;
        op = sep_before(seps, s, p2, &tl);
        if (op != (size_t)-1 && !(tl == 1 && s[op] == '.' && op > 0 && s[op - 1] == '.')) {
            pos = op;
            if (pos > 0 && s[pos - 1] == '?')
                pos--;
            continue;
        }
        /* "new Foo" */
        {
            size_t w = p2;

            while (w > 0 && is_idc((unsigned char)s[w - 1]))
                w--;
            if (p2 - w == 3 && memcmp(s + w, "new", 3) == 0)
                out[n - 1].isnew = 1;
        }
        return n;
    }
}

size_t sym_member_at(Syntax *syn, const Buffer *b, size_t y, size_t start)
{
    const char *seps = syn_member_seps(syn);
    const Line *l = &b->lines[y];
    size_t e = start, tl, op;
    const uint8_t *cl;

    if (!seps)
        return (size_t)-1;
    while (e > 0 && is_blank(l->s[e - 1]))
        e--;
    op = sep_before(seps, l->s, e, &tl);
    if (op == (size_t)-1 || op == 0)
        return (size_t)-1;
    if (tl == 1 && l->s[op] == '.' && l->s[op - 1] == '.')
        return (size_t)-1;
    {
        unsigned char p = (unsigned char)l->s[op - 1];

        if (p == '?' && op > 1)
            p = (unsigned char)l->s[op - 2];
        if (!is_idc(p) && p != ')' && p != ']')
            return (size_t)-1;
        if (tl == 1 && l->s[op] == '.' && isdigit(p)) {
            size_t k = op;

            while (k > 0 && isdigit((unsigned char)l->s[k - 1]))
                k--;
            if (k == 0 || !is_idc((unsigned char)l->s[k - 1]))
                return (size_t)-1;          /* a number like 3.5 */
        }
    }
    syn_update(syn, (Buffer *)b, y);
    cl = syn_classes(syn, b, y);
    if (cl && (cl[op] == SC_COMMENT || cl[op] == SC_STRING))
        return (size_t)-1;
    return op;
}

/* The innermost class whose block holds line y of the current document. */
static const Sym *enclosing_class(const Env *e, size_t y)
{
    const SymIndex *x = e->v[0];
    const Sym *best = NULL;
    size_t i;

    for (i = 0; i < x->n; i++)
        if (x->v[i].kind == RULE_CLASS && x->v[i].y0 <= y && y <= x->v[i].y1 &&
            x->v[i].name[0] && (!best || x->v[i].y0 >= best->y0))
            best = &x->v[i];
    return best;
}

static int is_ident(char c)
{
    return isalnum((unsigned char)c) || c == '_';
}

/* The type a name was last bound to above the cursor: "x = new Foo", "Foo $x", "x: Foo". */
static int find_bind(const Syntax *syn, const Buffer *b, size_t y, size_t xlimit,
                     const char *name, char *type, size_t cap)
{
    size_t nr, k, lines;
    const SynRule *r = syn_rules(syn, &nr);

    for (lines = 0; lines < 400; lines++) {
        const Line *l = &b->lines[y];
        size_t limit = lines == 0 ? xlimit : l->len, i;
        int found = 0;

        for (i = 0; i < limit; i++) {
            PatMatch m;

            if (!token_start(l->s, i))
                continue;
            for (k = 0; k < nr; k++)
                if (r[k].kind == RULE_BIND && pat_match(r[k].pat, l->s, limit, i, &m) &&
                    strcmp(m.name, name) == 0 && m.type[0]) {
                    /* "x = Foo::make(": remembered as "Foo::make", see settle */
                    size_t n = strlen(m.type), q;
                    int stat = 0;

                    for (q = i + 1; q + 1 < m.end && !stat; q++)
                        if (l->s[q] == ':' && l->s[q + 1] == ':' && is_ident(l->s[q - 1])) {
                            size_t c0 = q, m0 = q + 2;

                            while (c0 > i && is_ident(l->s[c0 - 1]))
                                c0--;
                            if (m.end - m0 >= n && memcmp(l->s + m0, m.type, n) == 0 &&
                                c0 < q && q - c0 + 2 + n < cap) {
                                memcpy(type, l->s + c0, q - c0);
                                memcpy(type + (q - c0), "::", 2);
                                memcpy(type + (q - c0) + 2, m.type, n);
                                type[q - c0 + 2 + n] = '\0';
                                stat = 1;
                            }
                        }
                    if (!stat)
                        put(type, cap, m.type, n);
                    found = 1;
                    break;
                }
        }
        if (found)
            return 1;
        if (y == 0)
            break;
        y--;
    }
    return 0;
}

/* Turns a type as written into a class that exists: a class name stays, a function name
 * gives its return type. */
/* The class an alias of the current file stands for ("use A\\Foo as Bar"); "" if none. */
static void alias_of(const Env *e, const char *name, char *out, size_t cap)
{
    size_t nr, k, y, n;
    const SynRule *r;

    out[0] = '\0';
    if (!e->cur || !e->cur->syn)
        return;
    r = syn_rules(e->cur->syn, &nr);
    n = e->cur->buf.nlines < 400 ? e->cur->buf.nlines : 400;      /* they sit at the top */
    for (y = 0; y < n; y++) {
        const Line *l = &e->cur->buf.lines[y];
        size_t i;

        for (i = 0; i < l->len; i++) {
            PatMatch m;

            if (!token_start(l->s, i))
                continue;
            for (k = 0; k < nr; k++)
                if (r[k].kind == RULE_ALIAS && pat_match(r[k].pat, l->s, l->len, i, &m) &&
                    strcmp(m.name, name) == 0 && m.type[0]) {
                    put(out, cap, m.type, strlen(m.type));
                    return;
                }
        }
    }
}

static int is_self_name(const char *n);

static void settle(const Env *e, const char *raw, char *out, size_t cap)
{
    char t[PM_NAME], r[PM_NAME];
    const char *colon = strstr(raw, "::");

    out[0] = '\0';
    if (colon) {
        /* "Foo::make": a static call; the declared return type, else the class itself
         * (the usual factory) */
        char cls[PM_NAME], c2[PM_NAME];
        FindCtx f;

        put(cls, sizeof cls, raw, (size_t)(colon - raw));
        settle(e, cls, c2, sizeof c2);
        if (!c2[0])
            return;
        memset(&f, 0, sizeof f);
        f.name = colon + 2;
        env_members(e, c2, find_cb, &f, 0);
        if (!f.found || !f.ret[0]) {
            put(out, cap, c2, strlen(c2));
            return;
        }
        norm_type(f.ret, r, sizeof r);
        if (is_self_name(r))
            put(out, cap, c2, strlen(c2));
        else
            settle(e, r, out, cap);
        return;
    }
    norm_type(raw, t, sizeof t);
    if (!t[0])
        return;
    if (!env_has_class(e, t)) {
        char a[PM_NAME];

        alias_of(e, t, a, sizeof a);
        if (a[0] && env_has_class(e, a)) {
            put(out, cap, a, strlen(a));
            return;
        }
    }
    if (env_has_class(e, t)) {
        put(out, cap, t, strlen(t));
        return;
    }
    if (t[0] >= 'a' && t[0] <= 'z') {
        char up[PM_NAME];                       /* TypeScript's string, number: String, Number */

        memcpy(up, t, strlen(t) + 1);
        up[0] = (char)(up[0] - 32);
        if (env_has_class(e, up)) {
            put(out, cap, up, strlen(up));
            return;
        }
    }
    if (env_function(e, t, r, sizeof r)) {
        norm_type(r, t, sizeof t);
        if (t[0] && env_has_class(e, t))
            put(out, cap, t, strlen(t));
    }
}

static int is_self_name(const char *n)
{
    return strcmp(n, "this") == 0 || strcmp(n, "self") == 0 || strcmp(n, "static") == 0 ||
           strcmp(n, "cls") == 0;
}

/* The class of the expression before the operator at (y, sep); "" if unknown. */
static void resolve_chain(const Env *e, Doc *cur, size_t y, size_t sep, char *out, size_t cap)
{
    Seg segs[SEG_MAX];
    size_t n, i;
    const Line *l = &cur->buf.lines[y];
    const char *seps = syn_member_seps(cur->syn);
    char t[PM_NAME];
    const Sym *ec;

    out[0] = '\0';
    if (!seps)
        return;
    {
        Seg rev[SEG_MAX];

        n = chain_parse(l->s, sep, seps, rev);
        if (n == 0)
            return;
        for (i = 0; i < n; i++)
            segs[i] = rev[n - 1 - i];
    }
    ec = enclosing_class(e, y);
    t[0] = '\0';
    if (segs[0].isnew) {
        settle(e, segs[0].name, t, sizeof t);
    } else if (is_self_name(segs[0].name) && !segs[0].call) {
        if (ec)
            put(t, sizeof t, ec->name, strlen(ec->name));
    } else if (strcmp(segs[0].name, "parent") == 0 && !segs[0].call) {
        if (ec && ec->ret[0])
            norm_type(ec->ret, t, sizeof t);
    } else if (segs[0].call) {
        char r[PM_NAME];

        if (env_function(e, segs[0].name, r, sizeof r))
            settle(e, r, t, sizeof t);
        else
            settle(e, segs[0].name, t, sizeof t);       /* Foo(...)->x: a constructor call */
    } else {
        char raw[PM_NAME];

        if (find_bind(cur->syn, &cur->buf, y, segs[0].dollar ? sep : sep, segs[0].name, raw,
                      sizeof raw))
            settle(e, raw, t, sizeof t);
        else if (!segs[0].dollar && env_has_class(e, segs[0].name))
            put(t, sizeof t, segs[0].name, strlen(segs[0].name));
        else if (!segs[0].dollar && env_variable(e, segs[0].name, raw, sizeof raw))
            settle(e, raw, t, sizeof t);
        if (segs[0].index)
            t[0] = '\0';
    }
    for (i = 1; i < n && t[0]; i++) {
        FindCtx f;
        char nt[PM_NAME];

        memset(&f, 0, sizeof f);
        f.name = segs[i].name;
        env_members(e, t, find_cb, &f, 0);
        if (!f.found || !f.ret[0]) {
            t[0] = '\0';
            break;
        }
        norm_type(f.ret, nt, sizeof nt);
        if (is_self_name(nt))
            continue;                   /* fluent: the class itself */
        if (segs[i].index)
            nt[0] = '\0';
        settle(e, nt, t, sizeof t);
    }
    put(out, cap, t, strlen(t));
}

static void alias_line(SymCache *c, char *line)
{
    char *p = line, *q, *arrow, name[PM_NAME], qual[PM_PATH];
    size_t n;
    int quoted;

    while (*p == ' ' || *p == '\t')
        p++;
    if (*p != '\'' && *p != '"')
        return;
    q = strchr(p + 1, *p);
    arrow = q ? strstr(q, "=>") : NULL;
    if (!arrow || (size_t)(q - p - 1) >= sizeof name || q == p + 1)
        return;
    memcpy(name, p + 1, (size_t)(q - p - 1));
    name[q - p - 1] = '\0';
    p = arrow + 2;
    while (*p == ' ' || *p == '\t')
        p++;
    /* Ns\Class::class, or the older 'Ns\Class' */
    quoted = *p == '\'' || *p == '"';
    if (quoted)
        p++;
    while (*p == '\\')
        p++;
    for (n = 0; is_idc((unsigned char)p[n]) || p[n] == '\\'; n++)
        ;
    if (n == 0 || n >= sizeof qual || (quoted ? (p[n] != '\'' && p[n] != '"') : strncmp(p + n, "::class", 7) != 0))
        return;
    memcpy(qual, p, n);
    qual[n] = '\0';
    {
        /* '\\' in a single-quoted string is one backslash */
        char *r = qual, *w = qual;

        for (; *r; r++)
            if (!(*r == '\\' && r[1] == '\\'))
                *w++ = *r;
        *w = '\0';
    }
    c->al_name = xrealloc(c->al_name, (c->nal + 1) * sizeof *c->al_name);
    c->al_qual = xrealloc(c->al_qual, (c->nal + 1) * sizeof *c->al_qual);
    c->al_name[c->nal] = xstrdup(name);
    c->al_qual[c->nal++] = xstrdup(qual);
}

/* The global class aliases of a Laravel project: 'URL' => Illuminate\\Support\\Facades\\URL::class
 * in config/app.php and in the files it includes with base_path() (October's
 * modules/system/aliases.php), read once. */
static void load_aliases(SymCache *c)
{
    FILE *f;
    char line[512], path[PATH_MAX + 64], more[4][PM_PATH];
    size_t nmore = 0, k;

    if (c->al_done)
        return;
    c->al_done = 1;
    rooted(c, path, sizeof path, "config/app.php");
    f = fopen(path, "r");
    if (!f)
        return;
    while (fgets(line, sizeof line, f)) {
        char *b = strstr(line, "base_path(");

        if (b && nmore < 4 && strstr(line, "include")) {
            char *a = strchr(b, '\''), *z;

            if (!a)
                a = strchr(b, '"');
            z = a ? strchr(a + 1, *a) : NULL;
            if (z && z - a - 1 > 4 && (size_t)(z - a - 1) < PM_PATH && memcmp(z - 4, ".php", 4) == 0) {
                memcpy(more[nmore], a + 1, (size_t)(z - a - 1));
                more[nmore++][z - a - 1] = '\0';
            }
            continue;
        }
        alias_line(c, line);
    }
    fclose(f);
    for (k = 0; k < nmore; k++) {
        rooted(c, path, sizeof path, more[k]);
        if ((f = fopen(path, "r")) == NULL)
            continue;
        while (fgets(line, sizeof line, f))
            alias_line(c, line);
        fclose(f);
    }
}

/* A global alias (Laravel facade: URL, Route, Session) written before the operator at (y, sep)
 * and not defined by any loaded file: its file joins the world. */
static void env_alias(SymCache *c, Env *e, Doc *cur, size_t y, size_t sep)
{
    Seg rev[SEG_MAX];
    const char *seps = syn_member_seps(cur->syn), *lang = syn_name(cur->syn);
    const Seg *s0;
    size_t n, i;

    if (!seps || (strcmp(lang, "PHP") != 0 && strcmp(lang, "PHP/HTML") != 0))
        return;
    n = chain_parse(cur->buf.lines[y].s, sep, seps, rev);
    if (n == 0)
        return;
    s0 = &rev[n - 1];
    if (s0->dollar || s0->call || s0->isnew || env_has_class(e, s0->name))
        return;
    load_aliases(c);
    for (i = 0; i < c->nal; i++)
        if (strcmp(c->al_name[i], s0->name) == 0) {
            char *f = find_class_file(c, c->al_qual[i], "php");

            if (f) {
                size_t k = e->n;

                env_add(e, index_of_path(c, f), 1);
                free(f);
                /* what the facade forwards to (its @see classes) comes with it */
                for (; k < e->n; k++)
                    if (e->depth[k] < INC_DEPTH)
                        env_includes(c, e, k);
            }
            return;
        }
}

static void add_class(SymCache *c, const char *fq, size_t n)
{
    if (c->ncls >= 60000 || n == 0)
        return;
    if (c->ncls == c->clscap) {
        c->clscap = c->clscap ? c->clscap * 2 : 1024;
        c->cls = xrealloc(c->cls, c->clscap * sizeof *c->cls);
    }
    c->cls[c->ncls++] = xstrndup(fq, n);
}

typedef struct {
    SymCache *c;
    const char *prefix;         /* the namespace of the PSR-4 directory being walked */
} WalkCtx;

static void walk_add(const char *rel, void *ctx)
{
    WalkCtx *w = ctx;
    size_t n = strlen(rel), i, pl;
    char fq[PM_PATH];

    if (n < 5 || strcmp(rel + n - 4, ".php") != 0 || strlen(w->prefix) + n >= sizeof fq)
        return;
    pl = strlen(w->prefix);
    memcpy(fq, w->prefix, pl);
    memcpy(fq + pl, rel, n - 4);
    fq[pl + n - 4] = '\0';
    for (i = 0; fq[i]; i++)
        if (fq[i] == '/')
            fq[i] = '\\';
    /* a class the classmap already listed */
    for (i = 0; i < w->c->ncls; i++)
        if (strcmp(w->c->cls[i], fq) == 0)
            return;
    add_class(w->c, fq, strlen(fq));
}

/* config/app.php aliases, then vendor/composer/autoload_classmap.php, then the project's own
 * PSR-4 directories (the classmap may be old: a class added since is only found there). It may
 * take long on a big project or a network disk: each call works until the deadline and goes on
 * at the next; the classes found so far are already usable. */
static void load_classes(SymCache *c)
{
    char line[1024];
    size_t i;

    if (c->cls_done)
        return;
    if (c->cl_phase == 0) {
        load_aliases(c);
        for (i = 0; i < c->nal; i++)
            add_class(c, c->al_qual[i], strlen(c->al_qual[i]));
        rooted(c, line, sizeof line, "vendor/composer/autoload_classmap.php");
        c->cl_file = fopen(line, "r");
        c->cl_phase = 1;
    }
    if (c->cl_phase == 1) {
        size_t n = 0;

        while (c->cl_file && fgets(line, sizeof line, c->cl_file)) {
            char fq[PM_PATH], *p = line;
            size_t k = 0;

            if ((++n & 255) == 0 && scan_left(c) < 0) {
                c->busy = 1;
                return;
            }
            while (*p == ' ')
                p++;
            if (*p != '\'')
                continue;
            for (p++; *p && *p != '\'' && k + 1 < sizeof fq; p++) {
                if (*p == '\\' && p[1] == '\\')
                    p++;
                fq[k++] = *p;
            }
            if (*p != '\'' || strstr(fq, "Composer\\") == fq)
                continue;
            add_class(c, fq, k);
            c->cl_opt++;
        }
        if (c->cl_file)
            fclose(c->cl_file);
        c->cl_file = NULL;
        c->cl_phase = 2;
        load_psr4(c);
        c->cl_i = 0;
    }
    while (c->cl_i != (size_t)-1 && c->cl_i < c->nps) {
        static const char *const prune[] = { "vendor", NULL };
        long left = scan_left(c);
        WalkCtx w;

        if (c->ps_dir[c->cl_i][0] != '.') {
            c->cl_i++;                  /* the project's own directories, not vendor */
            continue;
        }
        if (left < 0)
            left = 1;                   /* still one step, as in ensure_files */
        if (!c->cl_fs) {
            char top[PATH_MAX];

            rooted(c, top, sizeof top, c->ps_dir[c->cl_i]);
            c->cl_fs = files_scan_begin(top, prune);
        }
        w.c = c;
        w.prefix = c->ps_prefix[c->cl_i];
        if (!files_scan_step(c->cl_fs, walk_add, &w, left)) {
            c->busy = 1;
            return;
        }
        files_scan_free(c->cl_fs);
        c->cl_fs = NULL;
        c->cl_i++;
    }
    c->cls_done = 1;
}

static int prefix_ci(const char *s, const char *p, size_t pl)
{
    size_t i;

    for (i = 0; i < pl; i++)
        if (s[i] == '\0' || tolower((unsigned char)s[i]) != tolower((unsigned char)p[i]))
            return 0;
    return 1;
}

void sym_classes(SymCache *c, Doc *cur, const char *prefix, size_t plen, int full, ClassFn fn,
                 void *ctx)
{
    const char *lang = syn_name(cur->syn);
    size_t i, found = 0;

    if (strcmp(lang, "PHP") != 0 && strcmp(lang, "PHP/HTML") != 0)
        return;
    set_root(c, index_of_doc(c, cur)->key);
    load_classes(c);
    for (i = 0; i < c->ncls && found < 400; i++) {
        const char *fq = c->cls[i], *last = last_segment(fq);
        int rank;

        if (prefix_ci(last, prefix, plen))
            rank = strlen(last) == plen ? 0 : 1;
        else if (full && prefix_ci(fq, prefix, plen))
            rank = 2;
        else
            continue;
        fn(ctx, fq, rank);
        found++;
    }
}

int sym_class_fq(SymCache *c, Doc *cur, const char *name, char *out, size_t n)
{
    size_t i, nl = strlen(name), best_len = 0;
    const char *best = NULL;
    int best_rank = -1;
    long long saved = c->deadline_us;

    if (!nl)
        return 0;
    set_root(c, index_of_doc(c, cur)->key);
    load_aliases(c);
    for (i = 0; i < c->nal; i++)
        if (strcmp(c->al_name[i], name) == 0) {
            snprintf(out, n, "%s", c->al_qual[i]);
            return 1;
        }
    /* the whole list: this is asked once, when a name is accepted */
    c->deadline_us = 0;
    for (i = 0; !c->cls_done && i < 100000; i++)
        load_classes(c);
    c->deadline_us = saved;
    for (i = 0; i < c->ncls; i++) {
        const char *fq = c->cls[i];
        int rank;

        if (strcmp(last_segment(fq), name) != 0)
            continue;
        /* the project's own first, then the facades, then the shortest name */
        rank = strncmp(fq, "App\\", 4) == 0 ? 2 : strstr(fq, "\\Facades\\") ? 1 : 0;
        if (rank > best_rank || (rank == best_rank && strlen(fq) < best_len)) {
            best = fq;
            best_rank = rank;
            best_len = strlen(fq);
        }
    }
    if (!best)
        return 0;
    snprintf(out, n, "%s", best);
    return 1;
}

typedef struct {
    SymFn fn;
    void *ctx;
} Pass;

static int go_pkg_members(SymCache *c, const Doc *cur, const char *name, SymFn fn, void *ctx);
static int go_alias_members(SymCache *c, Env *e, const Doc *cur, const char *alias, SymFn fn, void *ctx);

int sym_members(SymCache *c, Doc *const *docs, size_t ndocs, Doc *cur, size_t y, size_t sep,
                SymFn fn, void *ctx)
{
    Env e;
    char t[PM_NAME];
    size_t i, j;

    env_build(c, docs, ndocs, cur, &e);
    env_alias(c, &e, cur, y, sep);
    resolve_chain(&e, cur, y, sep, t, sizeof t);
    if (t[0] && env_members(&e, t, fn, ctx, 0))
        return 1;
    if (strcmp(syn_name(cur->syn), "C#") == 0 || strcmp(syn_name(cur->syn), "Java") == 0) {
        /* a type not loaded yet (C# imports namespaces, not files; a Java class not imported yet)
         * is looked for by its file (TextUtils.cs), from the type found or the word before the dot */
        const char *ext = syn_name(cur->syn)[0] == 'C' ? "cs" : "java";
        char w[PM_NAME], *f;
        const Line *l = &cur->buf.lines[y];
        size_t st = sep;

        if (t[0]) {
            put(w, sizeof w, t, strlen(t));
        } else {
            while (st > 0 && (isalnum((unsigned char)l->s[st - 1]) || l->s[st - 1] == '_'))
                st--;
            put(w, sizeof w, l->s + st, sep - st);
        }
        if (isupper((unsigned char)w[0]) && (f = find_class_file(c, w, ext)) != NULL) {
            size_t k = e.n;

            env_add(&e, index_of_path(c, f), 1);
            free(f);
            for (; k < e.n; k++)
                env_includes(c, &e, k);
            if (env_members(&e, w, fn, ctx, 0))
                return 1;
        }
    }
    /* Go: a package of the module (store.Open), a plain word before the dot */
    if (!t[0] && strcmp(syn_name(cur->syn), "Go") == 0) {
        const Line *l = &cur->buf.lines[y];
        size_t st = sep;

        while (st > 0 && (isalnum((unsigned char)l->s[st - 1]) || l->s[st - 1] == '_'))
            st--;
        if (st < sep && sep - st < sizeof t && (st == 0 || (l->s[st - 1] != '.' && l->s[st - 1] != ')'))) {
            put(t, sizeof t, l->s + st, sep - st);
            if (go_alias_members(c, &e, cur, t, fn, ctx) || go_pkg_members(c, cur, t, fn, ctx))
                return 1;
        }
    }
    /* unknown type: every member of every class we know */
    for (i = 0; i < e.n; i++)
        for (j = 0; j < e.v[i]->n; j++) {
            const Sym *s = &e.v[i]->v[j];

            if (s->owner >= 0 && s->name[0])
                fn(ctx, s->name, s->kind, s->sig, s->ret, i == 0 ? 0 : 1);
        }
    return 0;
}

/* ---- the packages of a Go module ---------------------------------------- */

#define GO_DIRS 600                 /* folders of the module looked at */

/* The folder of cur and, if a go.mod is above it, the module's root and its name. */
static int go_module(SymCache *c, const Doc *cur, char *curdir)
{
    char dir[PATH_MAX], probe[PATH_MAX + 16], line[512], *sl;
    int up;

    if (!cur->buf.path || !sys_realpath(cur->buf.path, dir) || !(sl = strrchr(dir, '/')))
        return 0;
    *sl = '\0';
    snprintf(curdir, PATH_MAX, "%s", dir);
    for (up = 0; up < 16 && dir[0]; up++) {
        FILE *f;

        snprintf(probe, sizeof probe, "%s/go.mod", dir);
        if ((f = fopen(probe, "r")) != NULL) {
            char mod[PM_PATH] = "";

            while (fgets(line, sizeof line, f))
                if (strncmp(line, "module ", 7) == 0) {
                    size_t e = 7;

                    while (line[e] == ' ' || line[e] == '"')
                        e++;
                    put(mod, sizeof mod, line + e, strcspn(line + e, " \"\r\n"));
                    break;
                }
            fclose(f);
            if (!mod[0])
                return 0;
            if (strcmp(dir, c->groot) != 0) {
                size_t i;

                for (i = 0; i < c->ngpk; i++)
                    free(c->gpk[i].dir);
                c->ngpk = 0;
                c->gptime = 0;
                snprintf(c->groot, sizeof c->groot, "%s", dir);
            }
            snprintf(c->gmod, sizeof c->gmod, "%s", mod);
            return 1;
        }
        if (!(sl = strrchr(dir, '/')))
            break;
        *sl = '\0';
    }
    return 0;
}

/* The package of a folder: the clause of its first file that is not a test; "" if none. */
static void go_dir_package(const char *dir, char *out, size_t n)
{
    DIR *d = opendir(dir);
    struct dirent *de;

    out[0] = '\0';
    if (!d)
        return;
    while (!out[0] && (de = readdir(d)) != NULL) {
        size_t l = strlen(de->d_name);
        char path[PATH_MAX + 260];

        if (l < 4 || strcmp(de->d_name + l - 3, ".go") != 0 || de->d_name[0] == '.' ||
            (l > 8 && strcmp(de->d_name + l - 8, "_test.go") == 0))
            continue;
        snprintf(path, sizeof path, "%s/%s", dir, de->d_name);
        go_package(path, out, n);
    }
    closedir(d);
}

static void go_walk(SymCache *c, const char *dir, int depth, size_t *seen)
{
    DIR *d;
    struct dirent *de;
    char pkg[PM_NAME];

    if (++*seen > GO_DIRS)
        return;
    go_dir_package(dir, pkg, sizeof pkg);
    if (pkg[0] && strcmp(pkg, "main") != 0) {
        c->gpk = xrealloc(c->gpk, (c->ngpk + 1) * sizeof *c->gpk);
        snprintf(c->gpk[c->ngpk].name, sizeof c->gpk[c->ngpk].name, "%s", pkg);
        c->gpk[c->ngpk++].dir = xstrdup(dir);
    }
    if (depth >= 8 || !(d = opendir(dir)))
        return;
    while ((de = readdir(d)) != NULL) {
        char sub[PATH_MAX + 260];
        struct stat st;

        if (de->d_name[0] == '.' || de->d_name[0] == '_' || strcmp(de->d_name, "vendor") == 0 ||
            strcmp(de->d_name, "testdata") == 0 || strcmp(de->d_name, "node_modules") == 0)
            continue;
        snprintf(sub, sizeof sub, "%s/%s", dir, de->d_name);
        if (sys_lstat(sub, &st) == 0 && S_ISDIR(st.st_mode))
            go_walk(c, sub, depth + 1, seen);
    }
    closedir(d);
}

/* The packages of the module of cur (read again after ten seconds); 0 if cur is in none. */
static int go_packages(SymCache *c, const Doc *cur, char *curdir)
{
    long now = (long)time(NULL);

    if (!go_module(c, cur, curdir))
        return 0;
    if (!c->gptime || now - c->gptime >= 10) {
        size_t i, seen = 0;

        for (i = 0; i < c->ngpk; i++)
            free(c->gpk[i].dir);
        c->ngpk = 0;
        go_walk(c, c->groot, 0, &seen);
        c->gptime = now;
    }
    return 1;
}

/* The exported names (capitalised) of the Go files of a folder, tests left out. */
static void go_dir_members(SymCache *c, const char *dir, SymFn fn, void *ctx)
{
    DIR *d;
    struct dirent *de;

    if (!(d = opendir(dir)))
        return;
    while ((de = readdir(d)) != NULL) {
        size_t l = strlen(de->d_name), j;
        char path[PATH_MAX + 260];
        SymIndex *x;

        if (l < 4 || strcmp(de->d_name + l - 3, ".go") != 0 || de->d_name[0] == '.' ||
            (l > 8 && strcmp(de->d_name + l - 8, "_test.go") == 0))
            continue;
        snprintf(path, sizeof path, "%s/%s", dir, de->d_name);
        if (!(x = index_of_path(c, path)))
            continue;
        for (j = 0; j < x->n; j++) {
            const Sym *s = &x->v[j];

            if (s->owner < 0 && s->kind != RULE_METHOD && isupper((unsigned char)s->name[0]))
                fn(ctx, s->name, s->kind, s->sig, s->ret, 1);
        }
    }
    closedir(d);
}

/* The package of the module called name: its exported names. Returns 1 if there is one. */
static int go_pkg_members(SymCache *c, const Doc *cur, const char *name, SymFn fn, void *ctx)
{
    char curdir[PATH_MAX];
    size_t p;
    int found = 0;

    if (!go_packages(c, cur, curdir))
        return 0;
    for (p = 0; p < c->ngpk; p++)
        if (strcmp(c->gpk[p].name, name) == 0 && strcmp(c->gpk[p].dir, curdir) != 0) {
            go_dir_members(c, c->gpk[p].dir, fn, ctx);
            found = 1;
        }
    return found;
}

/* The import path cur gives the name alias (m "example.com/app/store"); "" if none. */
static void go_alias(const Doc *cur, const char *alias, char *out, size_t n)
{
    size_t y, lim = cur->buf.nlines < 300 ? cur->buf.nlines : 300, al = strlen(alias);
    int block = 0;

    out[0] = '\0';
    for (y = 0; y < lim; y++) {
        const char *s = cur->buf.lines[y].s, *q;
        size_t len = cur->buf.lines[y].len, i = 0;

        if (len >= 8 && memcmp(s, "import (", 8) == 0) {
            block = 1;
            continue;
        }
        if (block && len > 0 && s[0] == ')') {
            block = 0;
            continue;
        }
        if (!block) {
            if (len < 8 || memcmp(s, "import ", 7) != 0)
                continue;
            i = 7;
        }
        while (i < len && (s[i] == ' ' || s[i] == '\t'))
            i++;
        if (i + al < len && memcmp(s + i, alias, al) == 0 && (s[i + al] == ' ' || s[i + al] == '\t') &&
            (q = memchr(s + i + al, '"', len - i - al)) != NULL) {
            const char *z = memchr(q + 1, '"', len - (size_t)(q + 1 - s));

            if (z)
                put(out, n, q + 1, (size_t)(z - q - 1));
            return;
        }
    }
}

/* Go: the members after alias. of a package imported with that name: one of the module (its
 * folder), else one of the standard library (by the last element of its path). */
static int go_alias_members(SymCache *c, Env *e, const Doc *cur, const char *alias, SymFn fn, void *ctx)
{
    char path[PM_PATH], curdir[PATH_MAX];
    const char *last;
    size_t ml;

    go_alias(cur, alias, path, sizeof path);
    if (!path[0])
        return 0;
    if (go_module(c, cur, curdir) && (ml = strlen(c->gmod)) > 0 && strncmp(path, c->gmod, ml) == 0 &&
        (path[ml] == '\0' || path[ml] == '/')) {
        char dir[PATH_MAX + PM_PATH];

        snprintf(dir, sizeof dir, "%s%s", c->groot, path + ml);
        go_dir_members(c, dir, fn, ctx);
        return 1;
    }
    last = strrchr(path, '/');
    last = last ? last + 1 : path;
    return env_members(e, last, fn, ctx, 0);
}

int sym_go_package(SymCache *c, Doc *cur, const char *name, char *out, size_t n)
{
    char curdir[PATH_MAX];
    size_t p, rl;
    int found = 0;

    if (!go_packages(c, cur, curdir))
        return 0;
    rl = strlen(c->groot);
    for (p = 0; p < c->ngpk; p++) {
        const char *rel = c->gpk[p].dir + rl;
        char q[PM_PATH + PATH_MAX + 4];
        size_t y;

        if (strcmp(c->gpk[p].name, name) != 0 || strcmp(c->gpk[p].dir, curdir) == 0)
            continue;
        snprintf(out, n, "%s%s", c->gmod, rel);
        found = 1;
        /* of two packages with that name, the one the file already imports */
        snprintf(q, sizeof q, "\"%s%s\"", c->gmod, rel);
        for (y = 0; y < cur->buf.nlines && y < 200; y++)
            if (strstr_len(cur->buf.lines[y].s, cur->buf.lines[y].len, q))
                return 1;
    }
    if (found) {
        /* the first one, written again */
        for (p = 0; p < c->ngpk; p++)
            if (strcmp(c->gpk[p].name, name) == 0 && strcmp(c->gpk[p].dir, curdir) != 0) {
                snprintf(out, n, "%s%s", c->gmod, c->gpk[p].dir + rl);
                break;
            }
    }
    return found;
}

int sym_type_before(SymCache *c, Doc *const *docs, size_t ndocs, Doc *cur, size_t y, size_t sep,
                    char *out, size_t n)
{
    Env e;

    env_build(c, docs, ndocs, cur, &e);
    env_alias(c, &e, cur, y, sep);
    resolve_chain(&e, cur, y, sep, out, n);
    return out[0] != '\0';
}

/* Java: import static a.b.Cls.name; (or .*) on line y of cur: the class (Cls), its qualified name
 * and the member (name, or "" for all). Returns 1 if the line is one. */
static int java_static_import(const Line *l, char *fq, size_t fn_, char *cls, size_t cn, char *mem, size_t mn)
{
    const char *u, *d;
    size_t ul;

    if (l->len < 16 || memcmp(l->s, "import static ", 14) != 0)
        return 0;
    u = l->s + 14;
    for (ul = l->len - 14; ul > 0 && (u[ul - 1] == ';' || u[ul - 1] == ' '); ul--)
        ;
    for (d = u + ul; d > u && d[-1] != '.'; d--)
        ;
    if (d == u)
        return 0;
    put(mem, mn, d, (size_t)(u + ul - d));
    if (strcmp(mem, "*") == 0)
        mem[0] = '\0';
    put(fq, fn_, u, (size_t)(d - 1 - u));
    put(cls, cn, last_segment(fq), strlen(last_segment(fq)));
    return 1;
}

typedef struct {
    SymFn fn;
    void *ctx;
    const char *only;
} StaticCtx;

static void static_cb(void *ctx, const char *name, int kind, const char *sig, const char *ret, int rank)
{
    StaticCtx *s = ctx;

    (void)rank;
    if (s->only[0] && strcmp(s->only, name) != 0)
        return;
    s->fn(s->ctx, name, kind == RULE_METHOD ? RULE_FUNC : kind == RULE_PROP ? RULE_CONST : kind, sig, ret, 1);
}

void sym_globals(SymCache *c, Doc *const *docs, size_t ndocs, Doc *cur, SymFn fn, void *ctx)
{
    Env e;
    size_t i, j;
    StdCtx sc;

    env_build(c, docs, ndocs, cur, &e);
    for (i = 0; i < e.n; i++)
        for (j = 0; j < e.v[i]->n; j++) {
            const Sym *s = &e.v[i]->v[j];

            if (s->owner < 0 && s->name[0] && s->kind != RULE_METHOD)
                fn(ctx, s->name, s->kind, s->sig, s->ret, i == 0 ? 0 : 1);
        }
    if (strcmp(syn_name(cur->syn), "Java") == 0) {
        /* import static: the members it names are written without their class */
        size_t y, lim = cur->buf.nlines < 300 ? cur->buf.nlines : 300;

        for (y = 0; y < lim; y++) {
            char fq[PM_PATH], cls[PM_NAME], mem[PM_NAME];
            StaticCtx st;

            if (!java_static_import(&cur->buf.lines[y], fq, sizeof fq, cls, sizeof cls, mem, sizeof mem))
                continue;
            st.fn = fn;
            st.ctx = ctx;
            st.only = mem;
            env_members(&e, cls, static_cb, &st, 0);
        }
    }
    sc.fn = fn;
    sc.ctx = ctx;
    sc.member = 0;
    for (i = 0; i < e.nlib; i++)
        if (e.lib[i]) {
            std_globals(e.lib[i], std_cb, &sc);
            /* with "using namespace std" the contents of std are global names */
            if (e.lib[i] == c->lib[LIB_CPP])
                std_members(e.lib[i], "std", 3, std_cb, &sc);
        }
}

/* ---- the headers of a C project ---------------------------------------- */

#define HDR_MAX 400                 /* headers of the project looked at */
#define HDR_SYMS 400                /* names kept from one header */
#define HDR_BYTES (256L * 1024)

static int is_header(const char *path)
{
    const char *x = ext_of(path);

    return strcmp(x, "h") == 0 || strcmp(x, "hpp") == 0 || strcmp(x, "hh") == 0 ||
           strcmp(x, "hxx") == 0;
}

static const char *strstr_len(const char *hay, size_t n, const char *needle)
{
    size_t nl = strlen(needle), i;

    for (i = 0; i + nl <= n; i++)
        if (memcmp(hay + i, needle, nl) == 0)
            return hay + i;
    return NULL;
}

static int is_js_module(const char *path)
{
    static const char *const ok[] = { "js", "jsx", "ts", "tsx", "mjs", "cjs", "mts", "cts", NULL };
    const char *x = ext_of(path);
    size_t i, l = strlen(path);

    if (l > 5 && strcmp(path + l - 5, ".d.ts") == 0)
        return 0;
    for (i = 0; ok[i]; i++)
        if (strcmp(x, ok[i]) == 0)
            return 1;
    return 0;
}

static void hsym_add(struct Hdr *h, const char *name, size_t nl, int kind, const char *sig, size_t sl,
                     int def)
{
    char *n;

    if (nl == 0 || nl >= PM_NAME || h->n >= 400)
        return;
    h->v = xrealloc(h->v, (h->n + 1) * sizeof *h->v);
    n = xmalloc(nl + 1);
    memcpy(n, name, nl);
    n[nl] = '\0';
    h->v[h->n].name = n;
    h->v[h->n].sig = xmalloc(sl + 1);
    memcpy(h->v[h->n].sig, sig, sl);
    h->v[h->n].sig[sl] = '\0';
    h->v[h->n].ret = xstrdup("");
    h->v[h->n].kind = kind;
    h->v[h->n].def = def;
    h->v[h->n].ns = NULL;
    h->n++;
}

/* Skips the word w (and the blanks after it) at s[*i]; 1 if it was there. */
static int js_word(const char *s, size_t len, size_t *i, const char *w)
{
    size_t n = strlen(w);

    if (*i + n > len || memcmp(s + *i, w, n) != 0 || (*i + n < len && is_idc((unsigned char)s[*i + n])))
        return 0;
    *i += n;
    while (*i < len && (s[*i] == ' ' || s[*i] == '\t'))
        (*i)++;
    return 1;
}

static size_t js_ident(const char *s, size_t len, size_t i)
{
    while (i < len && (is_idc((unsigned char)s[i]) || s[i] == '$'))
        i++;
    return i;
}

/* The names a JavaScript or TypeScript file exports, read from its lines: export function,
 * class, const, interface, type, enum, export default function/class Name, export { a, b as c },
 * and in CommonJS exports.x = and module.exports = { a, b }. */
static void js_exports(const Buffer *b, struct Hdr *h)
{
    size_t y;

    for (y = 0; y < b->nlines; y++) {
        const char *s = b->lines[y].s;
        size_t len = b->lines[y].len, i = 0, e, p0, p1;
        int def = 0;

        if (js_word(s, len, &i, "export")) {
            if (js_word(s, len, &i, "default"))
                def = 1;
            js_word(s, len, &i, "declare");
            js_word(s, len, &i, "abstract");
            js_word(s, len, &i, "async");
            if (js_word(s, len, &i, "function")) {
                if (i < len && s[i] == '*')
                    i++;
                e = js_ident(s, len, i);
                for (p0 = e; p0 < len && s[p0] != '('; p0++)
                    ;
                for (p1 = p0; p1 < len && s[p1] != ')'; p1++)
                    ;
                hsym_add(h, s + i, e - i, RULE_FUNC, s + p0 + (p0 < len), p1 > p0 ? p1 - p0 - 1 : 0, def);
            } else if (js_word(s, len, &i, "class") || js_word(s, len, &i, "interface") ||
                       js_word(s, len, &i, "type") || js_word(s, len, &i, "enum")) {
                e = js_ident(s, len, i);
                hsym_add(h, s + i, e - i, RULE_CLASS, "", 0, def);
            } else if (!def && (js_word(s, len, &i, "const") || js_word(s, len, &i, "let") ||
                                js_word(s, len, &i, "var"))) {
                size_t k;
                int fn = 0;

                e = js_ident(s, len, i);
                for (k = e; k < len && s[k] != '='; k++)
                    ;
                p0 = k + 1;
                while (p0 < len && s[p0] == ' ')
                    p0++;
                if (p0 + 5 < len && memcmp(s + p0, "async", 5) == 0)
                    p0 += 5;
                while (p0 < len && s[p0] == ' ')
                    p0++;
                if (p0 + 8 <= len && memcmp(s + p0, "function", 8) == 0) {
                    fn = 1;
                    while (p0 < len && s[p0] != '(')
                        p0++;
                }
                if (p0 < len && s[p0] == '(') {
                    for (p1 = p0; p1 < len && s[p1] != ')'; p1++)
                        ;
                    if (fn || (p1 + 4 <= len && strstr_len(s + p1, len - p1, "=>")))
                        fn = 1;
                    if (fn) {
                        hsym_add(h, s + i, e - i, RULE_FUNC, s + p0 + 1, p1 > p0 ? p1 - p0 - 1 : 0, 0);
                        continue;
                    }
                }
                hsym_add(h, s + i, e - i, RULE_VAR, "", 0, 0);
            } else if (!def && i < len && s[i] == '{') {
                /* export { a, b as c } (also re-exported from another module) */
                i++;
                while (i < len && s[i] != '}') {
                    size_t a0, a1;

                    while (i < len && (s[i] == ' ' || s[i] == ','))
                        i++;
                    a0 = i;
                    a1 = js_ident(s, len, i);
                    i = a1;
                    while (i < len && s[i] == ' ')
                        i++;
                    if (js_word(s, len, &i, "as")) {
                        a0 = i;
                        a1 = js_ident(s, len, i);
                        i = a1;
                    }
                    if (a1 > a0 && !(a1 - a0 == 7 && memcmp(s + a0, "default", 7) == 0))
                        hsym_add(h, s + a0, a1 - a0, RULE_VAR, "", 0, 0);
                    if (a1 == a0)
                        i++;
                }
            } else if (def) {
                /* export default Name; */
                e = js_ident(s, len, i);
                if (e > i)
                    hsym_add(h, s + i, e - i, RULE_VAR, "", 0, 1);
            }
            continue;
        }
        /* CommonJS */
        i = 0;
        if (len > 8 && memcmp(s, "exports.", 8) == 0) {
            i = 8;
            e = js_ident(s, len, i);
            hsym_add(h, s + i, e - i, RULE_VAR, "", 0, 0);
        } else if (len > 15 && memcmp(s, "module.exports.", 15) == 0) {
            i = 15;
            e = js_ident(s, len, i);
            hsym_add(h, s + i, e - i, RULE_VAR, "", 0, 0);
        } else if (len > 14 && memcmp(s, "module.exports", 14) == 0) {
            i = 14;
            while (i < len && (s[i] == ' ' || s[i] == '='))
                i++;
            if (i < len && s[i] == '{') {
                i++;
                while (i < len && s[i] != '}') {
                    size_t a0, a1;

                    while (i < len && (s[i] == ' ' || s[i] == ','))
                        i++;
                    a0 = i;
                    a1 = js_ident(s, len, i);
                    if (a1 > a0)
                        hsym_add(h, s + a0, a1 - a0, RULE_VAR, "", 0, 0);
                    i = a1;
                    /* a: value — skip to the next comma at this level */
                    while (i < len && s[i] != ',' && s[i] != '}')
                        i++;
                    if (a1 == a0 && i < len && s[i] != '}')
                        i++;
                }
            } else {
                e = js_ident(s, len, i);
                if (e > i)
                    hsym_add(h, s + i, e - i, RULE_VAR, "", 0, 1);
            }
        }
    }
}

/* A Python file of the project, not one of a virtual environment or an installed package. */
static int is_py_module(const char *rel)
{
    static const char *const skip[] = { "venv", "env", "site-packages", "__pycache__", "dist-packages", NULL };
    size_t i;

    if (strcmp(ext_of(rel), "py") != 0)
        return 0;
    for (i = 0; skip[i]; i++) {
        size_t n = strlen(skip[i]);
        const char *p = rel;

        while ((p = strstr(p, skip[i])) != NULL) {
            if ((p == rel || p[-1] == '/') && p[n] == '/')
                return 0;
            p += n;
        }
    }
    return 1;
}

/* The public names a Python module defines at its top level: def, async def, class, and the
 * names it assigns (NAME = ..., name: type = ...); those starting with "_" are left out. */
static void py_exports(const Buffer *b, struct Hdr *h)
{
    size_t y;

    for (y = 0; y < b->nlines; y++) {
        const char *s = b->lines[y].s;
        size_t len = b->lines[y].len, i = 0, e, p0, p1;

        if (len == 0 || s[0] == ' ' || s[0] == '\t' || s[0] == '#' || s[0] == '_')
            continue;
        js_word(s, len, &i, "async");
        if (js_word(s, len, &i, "def")) {
            e = js_ident(s, len, i);
            if (e == i || s[i] == '_')
                continue;
            for (p0 = e; p0 < len && s[p0] != '('; p0++)
                ;
            for (p1 = p0; p1 < len && s[p1] != ')'; p1++)
                ;
            hsym_add(h, s + i, e - i, RULE_FUNC, s + p0 + (p0 < len), p1 > p0 ? p1 - p0 - 1 : 0, 0);
        } else if (js_word(s, len, &i, "class")) {
            e = js_ident(s, len, i);
            if (e > i && s[i] != '_')
                hsym_add(h, s + i, e - i, RULE_CLASS, "", 0, 0);
        } else {
            size_t k;
            int upper = 1;

            e = js_ident(s, len, 0);
            if (e == 0)
                continue;
            for (k = e; k < len && s[k] == ' '; k++)
                ;
            if (k < len && s[k] == ':') {
                while (k < len && s[k] != '=')
                    k++;
            }
            if (k >= len || s[k] != '=' || (k + 1 < len && s[k + 1] == '='))
                continue;
            for (k = 0; k < e; k++)
                if (s[k] >= 'a' && s[k] <= 'z')
                    upper = 0;
            /* keywords that look like assignments at the top level are not names */
            if ((e == 2 && memcmp(s, "if", 2) == 0) || (e == 5 && memcmp(s, "while", 5) == 0))
                continue;
            hsym_add(h, s, e, upper ? RULE_CONST : RULE_VAR, "", 0, 0);
        }
    }
}

/* The functions, classes and constants a PHP file defines at its top level (function, class,
 * interface, trait, enum, const, define), each with the namespace of the file. */
static void php_exports(const Buffer *b, struct Hdr *h)
{
    size_t y;
    char ns[PM_PATH] = "";

    for (y = 0; y < b->nlines; y++) {
        const char *s = b->lines[y].s;
        size_t len = b->lines[y].len, i = 0, e, p0, p1, before = h->n;

        if (len == 0 || s[0] == ' ' || s[0] == '\t')
            continue;
        if (js_word(s, len, &i, "namespace")) {
            for (e = i; e < len && s[e] != ';' && s[e] != ' ' && s[e] != '{'; e++)
                ;
            put(ns, sizeof ns, s + i, e - i);
            continue;
        }
        js_word(s, len, &i, "abstract");
        js_word(s, len, &i, "final");
        js_word(s, len, &i, "readonly");
        if (js_word(s, len, &i, "function")) {
            if (i < len && s[i] == '&')
                i++;
            e = js_ident(s, len, i);
            for (p0 = e; p0 < len && s[p0] != '('; p0++)
                ;
            for (p1 = p0; p1 < len && s[p1] != ')'; p1++)
                ;
            hsym_add(h, s + i, e - i, RULE_FUNC, s + p0 + (p0 < len), p1 > p0 ? p1 - p0 - 1 : 0, 0);
        } else if (js_word(s, len, &i, "class") || js_word(s, len, &i, "interface") ||
                   js_word(s, len, &i, "trait") || js_word(s, len, &i, "enum")) {
            e = js_ident(s, len, i);
            hsym_add(h, s + i, e - i, RULE_CLASS, "", 0, 0);
        } else if (js_word(s, len, &i, "const")) {
            e = js_ident(s, len, i);
            hsym_add(h, s + i, e - i, RULE_CONST, "", 0, 0);
        } else if (len > 8 && memcmp(s, "define(", 7) == 0 && (s[7] == '\'' || s[7] == '"')) {
            char q = s[7];

            for (e = 8; e < len && s[e] != q; e++)
                ;
            hsym_add(h, s + 8, e - 8, RULE_CONST, "", 0, 0);
            continue;                       /* define() is always global */
        }
        if (h->n > before && ns[0])
            h->v[h->n - 1].ns = xstrdup(ns);
    }
}

/* The public items a Rust file defines at its top level: pub (pub(crate) too) fn, struct, enum,
 * trait, union, type, const, static. */
static void rust_exports(const Buffer *b, struct Hdr *h)
{
    size_t y;

    for (y = 0; y < b->nlines; y++) {
        const char *s = b->lines[y].s;
        size_t len = b->lines[y].len, i = 0, e, p0, p1;
        int isfn;

        if (len < 5 || !js_word(s, len, &i, "pub"))
            continue;
        if (i < len && s[i] == '(') {
            while (i < len && s[i] != ')')
                i++;
            i++;
            while (i < len && (s[i] == ' ' || s[i] == '\t'))
                i++;
            if (i >= len)
                continue;
        }
        isfn = 0;
        if (js_word(s, len, &i, "use")) {
            /* a re-export: pub use a::b::X; pub use a::{X, Y as Z}; (the last name of each) */
            size_t st = i, k;

            while (i < len && s[i] != '{' && s[i] != ';')
                i++;
            if (i < len && s[i] == '{')
                st = i + 1;
            for (k = st; k <= len; k++) {
                if (k == len || s[k] == ',' || s[k] == '}' || s[k] == ';') {
                    size_t a = st, z = k, w;

                    while (a < z && s[a] == ' ')
                        a++;
                    while (z > a && s[z - 1] == ' ')
                        z--;
                    for (w = z; w > a && is_idc((unsigned char)s[w - 1]); w--)
                        ;
                    if (w < z && (z - w != 4 || memcmp(s + w, "self", 4) != 0) && s[w] != '*' &&
                        !(z - w == 1 && s[w] == '_'))
                        hsym_add(h, s + w, z - w, isupper((unsigned char)s[w]) ? RULE_CLASS : RULE_FUNC,
                                 "", 0, 0);
                    st = k + 1;
                    if (k == len || s[k] != ',')
                        break;
                }
            }
            continue;
        }
        if (js_word(s, len, &i, "const")) {
            js_word(s, len, &i, "unsafe");
            if (!js_word(s, len, &i, "fn")) {
                e = js_ident(s, len, i);
                if (e > i)
                    hsym_add(h, s + i, e - i, RULE_CONST, "", 0, 0);
                continue;
            }
            isfn = 1;                       /* pub const fn */
        }
        if (!isfn) {
            js_word(s, len, &i, "async");
            js_word(s, len, &i, "unsafe");
            if (js_word(s, len, &i, "extern") && i < len && s[i] == '"') {
                for (i++; i < len && s[i] != '"'; i++)
                    ;
                for (i++; i < len && s[i] == ' '; i++)
                    ;
            }
            isfn = js_word(s, len, &i, "fn");
        }
        if (isfn) {
            e = js_ident(s, len, i);
            if (e == i)
                continue;
            for (p0 = e; p0 < len && s[p0] != '('; p0++)
                ;
            for (p1 = p0; p1 < len && s[p1] != ')'; p1++)
                ;
            hsym_add(h, s + i, e - i, RULE_FUNC, s + p0 + (p0 < len), p1 > p0 ? p1 - p0 - 1 : 0, 0);
        } else if (js_word(s, len, &i, "struct") || js_word(s, len, &i, "enum") ||
                   js_word(s, len, &i, "trait") || js_word(s, len, &i, "union") ||
                   js_word(s, len, &i, "type")) {
            e = js_ident(s, len, i);
            if (e > i)
                hsym_add(h, s + i, e - i, RULE_CLASS, "", 0, 0);
        } else if (js_word(s, len, &i, "static")) {
            js_word(s, len, &i, "mut");
            e = js_ident(s, len, i);
            if (e > i)
                hsym_add(h, s + i, e - i, RULE_CONST, "", 0, 0);
        }
    }
}

/* The public types a Java file declares at its top level (public class, interface, enum,
 * record), each with the package of the file. */
static void java_exports(const Buffer *b, struct Hdr *h)
{
    size_t y;
    char pkg[PM_PATH] = "";

    for (y = 0; y < b->nlines; y++) {
        const char *s = b->lines[y].s;
        size_t len = b->lines[y].len, i = 0, e;

        if (len == 0 || s[0] == ' ' || s[0] == '\t')
            continue;
        if (js_word(s, len, &i, "package")) {
            for (e = i; e < len && s[e] != ';' && s[e] != ' '; e++)
                ;
            put(pkg, sizeof pkg, s + i, e - i);
            continue;
        }
        if (!js_word(s, len, &i, "public"))
            continue;
        while (js_word(s, len, &i, "abstract") || js_word(s, len, &i, "final") ||
               js_word(s, len, &i, "sealed") || js_word(s, len, &i, "strictfp") || js_word(s, len, &i, "static"))
            ;
        if (js_word(s, len, &i, "class") || js_word(s, len, &i, "interface") || js_word(s, len, &i, "enum") ||
            js_word(s, len, &i, "record")) {
            e = js_ident(s, len, i);
            if (e > i) {
                hsym_add(h, s + i, e - i, RULE_CLASS, "", 0, 0);
                if (pkg[0])
                    h->v[h->n - 1].ns = xstrdup(pkg);
            }
        }
    }
}

/* The types a C# file declares in its namespaces (not nested in another type), each with its
 * namespace; def is 1 for a public one (internal ones are seen only inside their project). */
static void cs_exports(const Buffer *b, struct Hdr *h)
{
    size_t y;
    char ns[PM_PATH] = "";
    int depth = 0, ns_depth = 0, cmt = 0;

    for (y = 0; y < b->nlines; y++) {
        const char *s = b->lines[y].s;
        size_t len = b->lines[y].len, i = 0, e, k;
        int pub = 0, at = depth;

        while (i < len && (s[i] == ' ' || s[i] == '\t'))
            i++;
        if (!cmt && js_word(s, len, &i, "namespace")) {
            for (e = i; e < len && s[e] != ';' && s[e] != ' ' && s[e] != '{'; e++)
                ;
            put(ns, sizeof ns, s + i, e - i);
            ns_depth = memchr(s + e, ';', len - e) ? depth : depth + 1;
        } else if (!cmt && at == ns_depth) {
            for (;;) {
                if (js_word(s, len, &i, "public"))
                    pub = 1;
                else if (!(js_word(s, len, &i, "internal") || js_word(s, len, &i, "static") ||
                           js_word(s, len, &i, "abstract") || js_word(s, len, &i, "sealed") ||
                           js_word(s, len, &i, "partial") || js_word(s, len, &i, "readonly") ||
                           js_word(s, len, &i, "unsafe") || js_word(s, len, &i, "ref")))
                    break;
            }
            if (js_word(s, len, &i, "class") || js_word(s, len, &i, "struct") || js_word(s, len, &i, "interface") ||
                js_word(s, len, &i, "enum") || js_word(s, len, &i, "record")) {
                js_word(s, len, &i, "struct");          /* record struct */
                js_word(s, len, &i, "class");           /* record class */
                e = js_ident(s, len, i);
                if (e > i) {
                    hsym_add(h, s + i, e - i, RULE_CLASS, "", 0, pub);
                    if (ns[0])
                        h->v[h->n - 1].ns = xstrdup(ns);
                }
            }
        }
        /* the braces of the line, outside strings and comments */
        for (k = 0; k < len; k++) {
            if (cmt) {
                if (s[k] == '*' && k + 1 < len && s[k + 1] == '/')
                    cmt = 0, k++;
                continue;
            }
            if (s[k] == '/' && k + 1 < len && s[k + 1] == '/')
                break;
            if (s[k] == '/' && k + 1 < len && s[k + 1] == '*') {
                cmt = 1;
                k++;
            } else if (s[k] == '"' || s[k] == '\'') {
                char q = s[k];

                for (k++; k < len && s[k] != q; k++)
                    if (s[k] == '\\')
                        k++;
            } else if (s[k] == '{') {
                depth++;
            } else if (s[k] == '}' && depth > 0) {
                depth--;
            }
        }
    }
}

/* The namespace of a C# document (the first namespace line), "" for the global one. */
static void cs_namespace(const Buffer *b, char *out, size_t n)
{
    size_t y;

    out[0] = '\0';
    for (y = 0; y < b->nlines && y < 200; y++) {
        const Line *l = &b->lines[y];
        size_t i = y == 0 && l->len >= 3 && memcmp(l->s, "\xef\xbb\xbf", 3) == 0 ? 3 : 0, e;

        while (i < l->len && (l->s[i] == ' ' || l->s[i] == '\t'))
            i++;
        if (l->len - i > 10 && memcmp(l->s + i, "namespace ", 10) == 0) {
            for (e = i + 10; e < l->len && l->s[e] != ';' && l->s[e] != ' ' && l->s[e] != '{'; e++)
                ;
            put(out, n, l->s + i + 10, e - i - 10);
            return;
        }
    }
}

/* The package of a Java document ("com.acme.app"), "" for the default one. */
static void java_package(const Buffer *b, char *out, size_t n)
{
    size_t y;

    out[0] = '\0';
    for (y = 0; y < b->nlines && y < 80; y++) {
        const Line *l = &b->lines[y];

        if (l->len > 8 && memcmp(l->s, "package ", 8) == 0) {
            size_t e = 8;

            while (e < l->len && l->s[e] != ';' && l->s[e] != ' ')
                e++;
            put(out, n, l->s + 8, e - 8);
            return;
        }
    }
}

/* The dotted name under which a Python file is imported: the folders above it that are packages
 * (they have __init__.py) and its name; a package's __init__.py is the package. */
static void py_module_name(const char *real, char *out, size_t n)
{
    char dir[PATH_MAX], probe_path[PATH_MAX + 16], parts[PATH_MAX];
    char *sl;
    struct stat st;
    size_t l;

    snprintf(dir, sizeof dir, "%s", real);
    sl = strrchr(dir, '/');
    if (!sl) {
        snprintf(out, n, "%s", real);
        return;
    }
    *sl = '\0';
    snprintf(parts, sizeof parts, "%s", sl + 1);
    l = strlen(parts);
    if (l > 3)
        parts[l - 3] = '\0';           /* .py */
    if (strcmp(parts, "__init__") == 0) {
        sl = strrchr(dir, '/');
        if (!sl) {
            snprintf(out, n, "%s", dir);
            return;
        }
        *sl = '\0';
        snprintf(parts, sizeof parts, "%s", sl + 1);
    }
    for (;;) {
        SBuf t = SBUF_INIT;

        snprintf(probe_path, sizeof probe_path, "%s/__init__.py", dir);
        if (stat(probe_path, &st) != 0)
            break;
        sl = strrchr(dir, '/');
        if (!sl)
            break;
        sbuf_adds(&t, sl + 1);
        sbuf_adds(&t, ".");
        sbuf_adds(&t, parts);
        sbuf_add(&t, "", 1);
        if (t.len <= sizeof parts)
            memcpy(parts, t.p, t.len);
        sbuf_free(&t);
        *sl = '\0';
    }
    snprintf(out, n, "%s", parts);
}

/* A macro that only guards the header against a second inclusion (XTED_BUFFER_H). */
static int guard_macro(const char *n)
{
    size_t l = strlen(n);

    if (l > 2 && strcmp(n + l - 2, "_H") == 0)
        return 1;
    return l > 3 && strcmp(n + l - 3, "_H_") == 0;
}

static size_t path_hash(const char *s)
{
    size_t h = 2166136261u;

    for (; *s; s++)
        h = (h ^ (unsigned char)*s) * 16777619u;
    return h;
}

/* Puts hdr[i] in the table by path, growing it to keep it at most half full. */
static void hdr_index(SymCache *c, size_t i)
{
    size_t k;

    if ((c->nhdr + 1) * 2 > c->hixcap) {
        size_t old = c->hixcap, *ov = c->hix, j;

        c->hixcap = c->hixcap ? c->hixcap * 2 : 256;
        c->hix = xmalloc(c->hixcap * sizeof *c->hix);
        memset(c->hix, 0, c->hixcap * sizeof *c->hix);
        for (j = 0; j < old; j++)
            if (ov[j]) {
                for (k = path_hash(c->hdr[ov[j] - 1].path) & (c->hixcap - 1); c->hix[k]; k = (k + 1) & (c->hixcap - 1))
                    ;
                c->hix[k] = ov[j];
            }
        free(ov);
    }
    for (k = path_hash(c->hdr[i].path) & (c->hixcap - 1); c->hix[k]; k = (k + 1) & (c->hixcap - 1))
        if (c->hix[k] == i + 1)
            return;
    c->hix[k] = i + 1;
}

static struct Hdr *hdr_find(SymCache *c, const char *path)
{
    size_t k;

    if (!c->hixcap)
        return NULL;
    for (k = path_hash(path) & (c->hixcap - 1); c->hix[k]; k = (k + 1) & (c->hixcap - 1))
        if (strcmp(c->hdr[c->hix[k] - 1].path, path) == 0)
            return &c->hdr[c->hix[k] - 1];
    return NULL;
}

/* The names of a header, read again when it changed; NULL if it cannot be read, or if there is
 * no time left to read it now (c->busy is set and the next call goes on). */
static struct Hdr *hdr_get(SymCache *c, const char *real)
{
    struct Hdr *h = NULL;
    struct stat st;
    long now = (long)time(NULL);
    size_t i;
    Buffer b;
    char err[128];
    SymIndex *x = NULL;
    int js;

    h = hdr_find(c, real);
    if (h && now - h->checked < 2)
        return h;
    if (stat(real, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size > HDR_BYTES)
        return h;
    js = is_js_module(real) ? 1 : strcmp(ext_of(real), "py") == 0 ? 2 : strcmp(ext_of(real), "php") == 0 ? 3 :
         strcmp(ext_of(real), "rs") == 0 ? 4 : strcmp(ext_of(real), "java") == 0 ? 5 :
         strcmp(ext_of(real), "cs") == 0 ? 6 : 0;
    if (h && h->mtime == (long)st.st_mtime && h->size == (long)st.st_size) {
        h->checked = now;
        return h;
    }
    if (c->deadline_us && scan_left(c) < 0) {
        c->busy = 1;
        return h;
    }
    buf_init(&b);
    if (buf_load(&b, real, err, sizeof err) != 0) {
        buf_free(&b);
        return h;
    }
    if (!js) {
        Syntax *syn = syn_detect(&b);

        x = sym_build(&b, syn);
        syn_free(syn);
    }
    if (!h) {
        if (c->nhdr == c->hdrcap) {
            c->hdrcap = c->hdrcap ? c->hdrcap * 2 : 64;
            c->hdr = xrealloc(c->hdr, c->hdrcap * sizeof *c->hdr);
        }
        h = &c->hdr[c->nhdr++];
        memset(h, 0, sizeof *h);
        h->path = xstrdup(real);
        hdr_index(c, c->nhdr - 1);
    } else {
        for (i = 0; i < h->n; i++) {
            free(h->v[i].name);
            free(h->v[i].sig);
            free(h->v[i].ret);
            free(h->v[i].ns);
        }
        free(h->v);
        h->v = NULL;
        h->n = 0;
    }
    if (js == 1)
        js_exports(&b, h);
    else if (js == 2)
        py_exports(&b, h);
    else if (js == 3)
        php_exports(&b, h);
    else if (js == 4)
        rust_exports(&b, h);
    else if (js == 5)
        java_exports(&b, h);
    else if (js == 6)
        cs_exports(&b, h);
    buf_free(&b);
    for (i = 0; x && i < x->n && h->n < HDR_SYMS; i++) {
        const Sym *s = &x->v[i];

        if (s->owner >= 0 || !s->name[0] || s->hidden || (s->kind == RULE_CONST && guard_macro(s->name)))
            continue;
        if (s->kind != RULE_FUNC && s->kind != RULE_CLASS && s->kind != RULE_CONST && s->kind != RULE_VAR)
            continue;
        h->v = xrealloc(h->v, (h->n + 1) * sizeof *h->v);
        h->v[h->n].name = xstrdup(s->name);
        h->v[h->n].sig = xstrdup(s->sig ? s->sig : "");
        h->v[h->n].ret = xstrdup(s->ret ? s->ret : "");
        h->v[h->n].kind = s->kind;
        h->v[h->n].def = 0;
        h->v[h->n].ns = NULL;
        h->n++;
    }
    if (x)
        sym_index_free(x);
    h->mtime = (long)st.st_mtime;
    h->size = (long)st.st_size;
    h->checked = now;
    return h;
}

/* The path of file seen from the folder of from (a file too): "x.h", "../src/x.h". */
static void rel_path(const char *from, const char *file, char *out, size_t n)
{
    char dir[PATH_MAX];
    char *sl;
    size_t last = 0, up = 0, k;
    SBuf r = SBUF_INIT;

    snprintf(dir, sizeof dir, "%s", from);
    sl = strrchr(dir, '/');
    if (sl)
        *sl = '\0';
    for (k = 0; dir[k] && file[k] && dir[k] == file[k]; k++)
        if (dir[k] == '/')
            last = k;
    if (!dir[k] && file[k] == '/')
        last = k;                           /* the file is below the folder */
    for (k = last; dir[k]; k++)
        if (dir[k] == '/')
            up++;
    for (k = 0; k < up; k++)
        sbuf_adds(&r, "../");
    sbuf_adds(&r, file + last + 1);
    sbuf_add(&r, "", 1);
    snprintf(out, n, "%s", r.p);
    sbuf_free(&r);
}

/* How a JS/TS file cur would write the import of module file mod: relative ("./x", "../lib/x"),
 * without the extension and without a final /index, unless its relative imports keep the
 * extension (Node's ES modules need it). */
static void js_spec(const SymIndex *cur, const char *mod, char *out, size_t n)
{
    char rel[PATH_MAX];
    size_t i, l;
    int keep = 0;
    char *dot, *sl;

    for (i = 0; i < cur->ninc; i++) {
        const char *s = cur->inc[i];

        if (s[0] == '.' && (s[1] == '/' || s[1] == '.') && strrchr(s, '.') > strrchr(s, '/'))
            keep = 1;
    }
    rel_path(cur->key, mod, rel, sizeof rel);
    if (!keep) {
        dot = strrchr(rel, '.');
        sl = strrchr(rel, '/');
        if (dot && (!sl || dot > sl))
            *dot = '\0';
        l = strlen(rel);
        if (l >= 6 && strcmp(rel + l - 6, "/index") == 0)
            rel[l - 6] = '\0';
        else if (strcmp(rel, "index") == 0)
            snprintf(rel, sizeof rel, ".");
    }
    if (strncmp(rel, "../", 3) == 0 || strcmp(rel, ".") == 0)
        snprintf(out, n, "%s", rel);
    else
        snprintf(out, n, "./%.4000s", rel);
}

/* How the file cur would write the include of hdr: like the includes it already has (the part of
 * hdr below the folder one of them is found from), else relative to the folder of cur. */
static void hdr_spec(const SymIndex *cur, const char *hdr, char *out, size_t n)
{
    size_t i;
    const char *d = cur->key;

    for (i = 0; i < cur->ninc && cur->incp; i++) {
        const char *spec = cur->inc[i], *p = cur->incp[i];
        size_t sl, pl;

        if (!p || !p[0] || spec[0] == ':' || strstr(spec, ".."))
            continue;
        sl = strlen(spec);
        pl = strlen(p);
        if (pl > sl + 1 && strcmp(p + pl - sl, spec) == 0 && p[pl - sl - 1] == '/' &&
            strncmp(hdr, p, pl - sl) == 0 && strchr(hdr + (pl - sl), '/') == NULL) {
            snprintf(out, n, "%s", hdr + (pl - sl));
            return;
        }
    }
    for (i = 0; i < cur->ninc && cur->incp; i++) {
        const char *spec = cur->inc[i], *p = cur->incp[i];
        size_t sl, pl;

        if (!p || !p[0] || spec[0] == ':' || strstr(spec, ".."))
            continue;
        sl = strlen(spec);
        pl = strlen(p);
        if (pl > sl + 1 && strcmp(p + pl - sl, spec) == 0 && p[pl - sl - 1] == '/' &&
            strncmp(hdr, p, pl - sl) == 0) {
            snprintf(out, n, "%s", hdr + (pl - sl));
            return;
        }
    }
    rel_path(d, hdr, out, n);
}

/* PHP. With Composer: the functions and constants of the files it loads ("autoload": {"files"}),
 * with "function Ns\\f" / "const Ns\\C" for those in a namespace ("" for the global ones: no import).
 * Without Composer: the functions, classes and constants of the other files of the project that
 * have no namespace, with their path for a require_once. */
static void php_project(SymCache *c, Env *e, HdrFn fn, void *ctx)
{
    char path[PATH_MAX], spec[PATH_MAX + 32];
    struct stat st;
    size_t i, j, k, seen = 0;
    int composer;

    rooted(c, path, sizeof path, "composer.json");
    composer = stat(path, &st) == 0;
    if (composer) {
        FILE *f = fopen(path, "r");
        char *txt;
        size_t n;
        const char *p;

        if (!f)
            return;
        txt = xmalloc(256 * 1024 + 1);
        n = fread(txt, 1, 256 * 1024, f);
        fclose(f);
        txt[n] = '\0';
        for (p = strstr(txt, "\"files\""); p; p = strstr(p + 7, "\"files\"")) {
            const char *q = strchr(p, '['), *end = q ? strchr(q, ']') : NULL;

            while (q && end && q < end) {
                const char *a = strchr(q, '"'), *b;
                char rel[PATH_MAX], *real;
                struct Hdr *h;

                if (!a || a > end)
                    break;
                b = strchr(a + 1, '"');
                if (!b || b > end)
                    break;
                put(rel, sizeof rel, a + 1, (size_t)(b - a - 1));
                q = b + 1;
                rooted(c, path, sizeof path, rel);
                real = sys_realpath(path, NULL);
                if (!real)
                    continue;
                h = hdr_get(c, real);
                for (j = 0; h && j < h->n; j++) {
                    const HSym *s = &h->v[j];

                    if (s->kind == RULE_CLASS)
                        continue;           /* classes come through Composer's maps and "use" */
                    if (s->ns)
                        snprintf(spec, sizeof spec, "%s %.200s\\%s", s->kind == RULE_FUNC ? "function" : "const",
                                 s->ns, s->name);
                    else
                        spec[0] = '\0';
                    fn(ctx, s->name, s->kind, s->sig, s->ret, spec);
                }
                free(real);
            }
        }
        free(txt);
        return;
    }
    if (!ensure_files(c))
        return;
    for (i = 0; i < c->nfiles && seen < HDR_MAX; i++) {
        const char *rel = c->files[i];
        size_t rl = strlen(rel);
        char *real;
        struct Hdr *h;
        int visible = 0, nsd = 0;

        if (strcmp(ext_of(rel), "php") != 0 || (rl > 10 && strcmp(rel + rl - 10, ".blade.php") == 0))
            continue;
        seen++;
        rooted(c, path, sizeof path, rel);
        real = sys_realpath(path, NULL);
        if (!real)
            continue;
        for (k = 0; k < e->n; k++)
            if (e->v[k]->key && strcmp(e->v[k]->key, real) == 0)
                visible = 1;
        h = visible ? NULL : hdr_get(c, real);
        for (j = 0; h && j < h->n; j++)
            if (h->v[j].ns)
                nsd = 1;                    /* a namespace without an autoloader: not this way */
        if (h && h->n && !nsd) {
            rel_path(e->v[0]->key, real, spec, sizeof spec);
            for (j = 0; j < h->n; j++)
                fn(ctx, h->v[j].name, h->v[j].kind, h->v[j].sig, h->v[j].ret, spec);
        }
        free(real);
    }
}

/* Rust: the files below dir, with their module path from top ("net/http.rs" and
 * "net/http/mod.rs" are net::http) after prefix (crate, or the library's name). Only the
 * modules of the list mods (" a b ") at the first level, if given; the file root (lib.rs) is
 * the prefix itself. */
typedef struct {
    SymCache *c;
    const char *top, *self, *prefix, *mods;
    const char *rootmods;           /* the modules the crate's root declares (" a b ") */
    char ppath[PATH_MAX + 16];      /* the last parent module file read, and what it declares */
    char pmods[4096];
    size_t seen;
    HdrFn fn;
    void *ctx;
} RustWalk;

static void rust_mods(const char *path, int pub_only, char *out, size_t n);

/* A module file is part of the crate only if its parent declares it (mod net; in lib.rs, mod
 * http; in net.rs or net/mod.rs). */
static int rust_declared(RustWalk *w, const char *mod)
{
    char want[PM_NAME + 2], parent[PATH_MAX + 16];
    const char *seg = mod, *sl;
    struct stat st;

    while ((sl = strchr(seg, '/')) != NULL || seg == mod) {
        size_t n = sl ? (size_t)(sl - seg) : strlen(seg);

        if (n + 2 >= sizeof want)
            return 0;
        snprintf(want, sizeof want, " %.*s ", (int)n, seg);
        if (seg == mod) {
            if (w->rootmods && !strstr(w->rootmods, want))
                return 0;
        } else {
            /* the parent: top/a/b.rs or top/a/b/mod.rs for the part of mod before seg */
            snprintf(parent, sizeof parent, "%s/%.*s.rs", w->top, (int)(seg - mod - 1), mod);
            if (stat(parent, &st) != 0)
                snprintf(parent, sizeof parent, "%s/%.*s/mod.rs", w->top, (int)(seg - mod - 1), mod);
            if (strcmp(parent, w->ppath) != 0) {
                snprintf(w->ppath, sizeof w->ppath, "%s", parent);
                rust_mods(parent, 0, w->pmods, sizeof w->pmods);
            }
            if (!strstr(w->pmods, want))
                return 0;
        }
        if (!sl)
            break;
        seg = sl + 1;
    }
    return 1;
}

static void rust_emit(RustWalk *w, const char *path, const char *mod)
{
    char spec[PATH_MAX + PM_NAME + 16], mp[PATH_MAX];
    struct Hdr *h;
    size_t j, k;

    if (!(h = hdr_get(w->c, path)) || !h->n)
        return;
    for (j = 0, k = 0; mod[j] && k + 3 < sizeof mp; j++) {
        if (mod[j] == '/') {
            mp[k++] = ':';
            mp[k++] = ':';
        } else
            mp[k++] = mod[j];
    }
    mp[k] = '\0';
    for (j = 0; j < h->n; j++) {
        snprintf(spec, sizeof spec, "%s%s%.2000s::%s", w->prefix, mp[0] ? "::" : "", mp, h->v[j].name);
        w->fn(w->ctx, h->v[j].name, h->v[j].kind, h->v[j].sig, h->v[j].ret, spec);
    }
}

static void rust_walk(RustWalk *w, const char *dir, int depth)
{
    DIR *d;
    struct dirent *de;
    size_t tl = strlen(w->top);

    if (depth > 8 || !(d = opendir(dir)))
        return;
    while ((de = readdir(d)) != NULL && w->seen < HDR_MAX) {
        char path[PATH_MAX + 260], mod[PATH_MAX], first[PM_NAME + 2];
        struct stat st;
        size_t l = strlen(de->d_name), m;

        if (de->d_name[0] == '.')
            continue;
        snprintf(path, sizeof path, "%s/%s", dir, de->d_name);
        if (sys_lstat(path, &st) != 0)
            continue;
        if (S_ISDIR(st.st_mode)) {
            /* src/bin holds other programs, not modules of this crate */
            if (!(strcmp(dir, w->top) == 0 && strcmp(de->d_name, "bin") == 0))
                rust_walk(w, path, depth + 1);
            continue;
        }
        if (l < 4 || strcmp(de->d_name + l - 3, ".rs") != 0 || strcmp(path, w->self) == 0)
            continue;
        if (strcmp(dir, w->top) == 0 && (strcmp(de->d_name, "lib.rs") == 0 || strcmp(de->d_name, "main.rs") == 0))
            continue;                       /* a crate's root: its names are the prefix's */
        snprintf(mod, sizeof mod, "%s", path + tl + 1);
        mod[strlen(mod) - 3] = '\0';
        m = strlen(mod);
        if (m > 4 && strcmp(mod + m - 4, "/mod") == 0)
            mod[m - 4] = '\0';
        if (w->mods) {
            snprintf(first, sizeof first, " %.*s ", (int)strcspn(mod, "/") < PM_NAME - 1 ?
                     (int)strcspn(mod, "/") : PM_NAME - 1, mod);
            if (!strstr(w->mods, first))
                continue;
        }
        if (!rust_declared(w, mod))
            continue;
        w->seen++;
        rust_emit(w, path, mod);
    }
    closedir(d);
}

/* The modules a crate root declares (mod x; pub mod y;), as " x y "; only the pub ones (not
 * pub(crate)) if pub_only. */
static void rust_mods(const char *path, int pub_only, char *out, size_t n)
{
    FILE *f = fopen(path, "r");
    char line[512];
    size_t o = 0;

    out[0] = '\0';
    if (!f)
        return;
    out[o++] = ' ';
    while (fgets(line, sizeof line, f)) {
        const char *p = line;
        int pub = strncmp(p, "pub ", 4) == 0;
        size_t e;

        if (pub)
            p += 4;
        else if (strncmp(p, "pub(", 4) == 0) {
            p = strchr(p, ')');
            if (!p)
                continue;
            for (p++; *p == ' '; p++)
                ;
        }
        if (strncmp(p, "mod ", 4) != 0 || (pub_only && !pub))
            continue;
        p += 4;
        for (e = 0; is_idc((unsigned char)p[e]); e++)
            ;
        if (e > 0 && o + e + 2 < n) {
            memcpy(out + o, p, e);
            o += e;
            out[o++] = ' ';
        }
    }
    out[o] = '\0';
    fclose(f);
}

/* Rust. In the library (or a crate with no lib.rs) the other modules of src/ are crate::...; in a
 * program (src/main.rs next to lib.rs, src/bin/...) its own modules are crate::... and the
 * library is reached by its name (bat::output::OutputType) through what lib.rs makes pub. */
static void rust_project(SymCache *c, const char *self, HdrFn fn, void *ctx)
{
    char dir[PATH_MAX], probe[PATH_MAX + 32], src[PATH_MAX + 8], *sl;
    char lib[PATH_MAX + 16], name[PM_NAME] = "", mods[4096], rmods[4096], line[256];
    struct stat st;
    RustWalk w;
    FILE *f;
    size_t sl2;
    int haslib, inbin, ismain;

    snprintf(dir, sizeof dir, "%s", self);
    for (;;) {
        if ((sl = strrchr(dir, '/')) == NULL || sl == dir)
            return;
        *sl = '\0';
        snprintf(probe, sizeof probe, "%s/Cargo.toml", dir);
        if (stat(probe, &st) == 0)
            break;
    }
    snprintf(src, sizeof src, "%s/src", dir);
    sl2 = strlen(src);
    if (strncmp(self, src, sl2) != 0 || self[sl2] != '/')
        return;                             /* only a file of src/ belongs to the crate */
    if ((f = fopen(probe, "r")) != NULL) {
        int pkg = 0;

        while (fgets(line, sizeof line, f)) {
            char *q;

            if (line[0] == '[')
                pkg = strncmp(line, "[package]", 9) == 0;
            else if (pkg && !name[0] && strncmp(line, "name", 4) == 0 && (q = strchr(line, '"')) != NULL) {
                size_t k;

                for (k = 0, q++; *q && *q != '"' && k + 1 < sizeof name; q++)
                    name[k++] = *q == '-' ? '_' : *q;
                name[k] = '\0';
            }
        }
        fclose(f);
    }
    snprintf(lib, sizeof lib, "%s/lib.rs", src);
    haslib = stat(lib, &st) == 0;
    inbin = strncmp(self + sl2, "/bin/", 5) == 0;
    ismain = strcmp(self + sl2, "/main.rs") == 0;
    memset(&w, 0, sizeof w);
    w.c = c;
    w.self = self;
    w.fn = fn;
    w.ctx = ctx;
    if (!haslib || (!inbin && !ismain)) {
        /* the library (or the one program): every module, and the names of the root */
        char root[PATH_MAX + 16];

        snprintf(root, sizeof root, "%s/%s", src, haslib ? "lib.rs" : "main.rs");
        rust_mods(root, 0, rmods, sizeof rmods);
        w.rootmods = stat(root, &st) == 0 ? rmods : NULL;
        w.top = src;
        w.prefix = "crate";
        rust_walk(&w, src, 0);
        if (haslib && strcmp(self, lib) != 0)
            rust_emit(&w, lib, "");
        return;
    }
    if (inbin) {
        /* src/bin/name/main.rs and its modules; src/bin/name.rs has none */
        const char *b0 = self + sl2 + 5, *b1 = strchr(b0, '/');

        if (b1) {
            char bdir[2 * PATH_MAX + 16], root[2 * PATH_MAX + 32];

            snprintf(bdir, sizeof bdir, "%s/bin/%.*s", src, (int)(b1 - b0), b0);
            snprintf(root, sizeof root, "%s/main.rs", bdir);
            rust_mods(root, 0, rmods, sizeof rmods);
            w.rootmods = rmods;
            w.top = bdir;
            w.prefix = "crate";
            rust_walk(&w, bdir, 0);
        }
    } else {
        /* src/main.rs: the modules it declares are its own */
        rust_mods(self, 0, mods, sizeof mods);
        w.top = src;
        w.prefix = "crate";
        w.mods = mods;
        rust_walk(&w, src, 0);
    }
    if (!name[0])
        return;
    rust_mods(lib, 1, mods, sizeof mods);
    w.rootmods = NULL;
    w.ppath[0] = '\0';
    w.top = src;
    w.prefix = name;
    w.mods = mods;
    rust_walk(&w, src, 0);
    rust_emit(&w, lib, "");
}

/* The text of a small file (at most 256 KB), NUL-terminated; NULL if it cannot be read. */
static char *read_small(const char *path)
{
    FILE *f = fopen(path, "r");
    char *t;
    size_t n;

    if (!f)
        return NULL;
    t = xmalloc(256 * 1024 + 1);
    n = fread(t, 1, 256 * 1024, f);
    fclose(f);
    t[n] = '\0';
    return t;
}

/* A module name as both build tools may write it: lower case, without - _ . (my-lib, myLib). */
static void jm_norm(const char *s, size_t n, SBuf *out)
{
    size_t i;

    for (i = 0; i < n; i++)
        if (s[i] != '-' && s[i] != '_' && s[i] != '.' && s[i] != ' ' && s[i] != '\t')
            sbuf_addf(out, "%c", tolower((unsigned char)s[i]));
}

/* Cuts the regions <open>...</close> out of t (in place). */
static void cut_regions(char *t, const char *open, const char *close)
{
    char *a, *z;
    size_t cl = strlen(close);

    while ((a = strstr(t, open)) != NULL) {
        if (!(z = strstr(a, close))) {
            *a = '\0';
            return;
        }
        memmove(a, z + cl, strlen(z + cl) + 1);
    }
}

/* The text between <tag> and </tag> after p (up to end), "" if none: into out. */
static char *xml_value(const char *p, const char *end, const char *tag, char *out, size_t n)
{
    char open[40], close[40];
    const char *a, *z;

    snprintf(open, sizeof open, "<%s>", tag);
    snprintf(close, sizeof close, "</%s>", tag);
    out[0] = '\0';
    a = strstr(p, open);
    if (!a || (end && a > end))
        return out;
    a += strlen(open);
    z = strstr(a, close);
    if (z && (!end || z <= end))
        put(out, n, a, (size_t)(z - a));
    return out;
}

/* Maven: the module's name (its artifactId), its parent's, and the artifactIds of its
 * dependencies, those of scope test apart. <dependencyManagement> only pins versions and the
 * plugins of <build> have dependencies of their own: neither counts. */
static void jm_maven(struct JMod *m, char *t, SBuf *deps, SBuf *tdeps)
{
    char *par, *pe, *d, v[PM_NAME];

    cut_regions(t, "<!--", "-->");
    cut_regions(t, "<dependencyManagement>", "</dependencyManagement>");
    cut_regions(t, "<build>", "</build>");
    par = strstr(t, "<parent>");
    pe = par ? strstr(par, "</parent>") : NULL;
    m->parent = xstrdup(par && pe ? xml_value(par, pe, "artifactId", v, sizeof v) : "");
    if (par && pe)
        memset(par, ' ', (size_t)(pe + 9 - par));
    {
        SBuf nm = SBUF_INIT;

        xml_value(t, NULL, "artifactId", v, sizeof v);
        jm_norm(v, strlen(v), &nm);
        sbuf_add(&nm, "", 1);
        m->name = xstrdup(nm.p);
        sbuf_free(&nm);
    }
    for (d = strstr(t, "<dependency>"); d; d = strstr(d + 1, "<dependency>")) {
        char *de = strstr(d, "</dependency>"), scope[32];

        if (!de)
            break;
        xml_value(d, de, "artifactId", v, sizeof v);
        xml_value(d, de, "scope", scope, sizeof scope);
        if (!v[0])
            continue;
        jm_norm(v, strlen(v), strcmp(scope, "test") == 0 ? tdeps : deps);
        sbuf_adds(strcmp(scope, "test") == 0 ? tdeps : deps, " ");
    }
}

/* Gradle: the projects a build file depends on, written project(':core'), project(":libs:core"),
 * project(path: ':core') or with the accessors projects.core / projects.libs.myLib; those of a
 * test configuration (testImplementation...) apart. */
static void jm_gradle(char *t, SBuf *deps, SBuf *tdeps)
{
    char *line = t;

    while (line && *line) {
        char *nl = strchr(line, '\n'), *p, *cm;
        int test;

        if (nl)
            *nl = '\0';
        if ((cm = strstr(line, "//")) != NULL)
            *cm = '\0';
        for (p = line; *p == ' ' || *p == '\t'; p++)
            ;
        test = strncmp(p, "test", 4) == 0 || strncmp(p, "androidTest", 11) == 0;
        for (p = line; (p = strstr(p, "project(")) != NULL; p += 8) {
            char *q = p + 8, *z, *b;

            if (strncmp(q, "path", 4) == 0)         /* project(path: ':core') */
                for (q += 4; *q == ' ' || *q == ':' || *q == '='; q++)
                    ;
            if (*q != '\'' && *q != '"')
                continue;
            if (!(z = strchr(q + 1, *q)))
                break;
            for (b = z; b > q + 1 && b[-1] != ':'; b--)
                ;
            jm_norm(b, (size_t)(z - b), test ? tdeps : deps);
            sbuf_adds(test ? tdeps : deps, " ");
        }
        for (p = line; (p = strstr(p, "projects.")) != NULL; p += 9) {
            char *b = p + 9, *z = b, *last = b;

            if (p > line && (is_idc((unsigned char)p[-1]) || p[-1] == '.'))
                continue;
            while (is_idc((unsigned char)*z) || (*z == '.' && is_idc((unsigned char)z[1]))) {
                if (*z == '.')
                    last = z + 1;
                z++;
            }
            if (z > b) {
                jm_norm(last, (size_t)(z - last), test ? tdeps : deps);
                sbuf_adds(test ? tdeps : deps, " ");
            }
        }
        line = nl ? nl + 1 : NULL;
    }
}

/* Gradle's settings: the projects whose folder is not their name (project(':core').projectDir =
 * file('libs/engine'), File(rootDir, "libs/engine")), as "libs/engine/" -> "core" pairs in map
 * (" dir=name " entries). */
static void jm_settings(SymCache *c, SBuf *map)
{
    static const char *const names[] = { "settings.gradle", "settings.gradle.kts" };
    size_t k;

    for (k = 0; k < 2; k++) {
        char path[PATH_MAX], *t, *p;

        rooted(c, path, sizeof path, names[k]);
        if (!(t = read_small(path)))
            continue;
        for (p = strstr(t, "project("); p; p = strstr(p + 8, "project(")) {
            char *q = p + 8, *z, *b, *dir, *dz, *eol;

            if (*q != '\'' && *q != '"')
                continue;
            if (!(z = strchr(q + 1, *q)))
                break;
            eol = strchr(z, '\n');
            dir = strstr(z, ".projectDir");
            if (!dir || (eol && dir > eol))
                continue;
            /* the last string of the line: the folder, relative to the root */
            for (dz = eol ? eol : z + strlen(z); dz > dir && *dz != '\'' && *dz != '"'; dz--)
                ;
            for (b = dz - 1; b > dir && *b != *dz; b--)
                ;
            if (dz <= dir || b <= dir)
                continue;
            b++;
            while (b < dz && (*b == '.' || *b == '/') && (b[0] != '.' || b[1] == '/'))
                b++;                        /* ./libs/engine */
            sbuf_adds(map, " ");
            sbuf_add(map, b, (size_t)(dz - b));
            if (dz > b && dz[-1] != '/')
                sbuf_adds(map, "/");
            sbuf_adds(map, "=");
            {
                char *seg;

                for (seg = z; seg > q + 1 && seg[-1] != ':'; seg--)
                    ;
                jm_norm(seg, (size_t)(z - seg), map);
            }
            sbuf_adds(map, " ");
        }
        free(t);
    }
    sbuf_add(map, "", 1);
}

/* Java: the modules of a Maven or Gradle build (the folders of pom.xml, build.gradle), with their
 * names and the modules they depend on (" core base "), normalised by jm_norm. */
static void java_modules(SymCache *c)
{
    size_t i;
    SBuf map = SBUF_INIT;

    if (c->jm_done)
        return;
    c->jm_done = 1;
    jm_settings(c, &map);
    for (i = 0; i < c->nfiles && c->njm < 200; i++) {
        const char *rel = c->files[i], *base = strrchr(rel, '/');
        char path[PATH_MAX], *t;
        SBuf deps = SBUF_INIT, tdeps = SBUF_INIT;
        struct JMod *m;
        int gradle;

        base = base ? base + 1 : rel;
        gradle = strcmp(base, "build.gradle") == 0 || strcmp(base, "build.gradle.kts") == 0;
        if (!gradle && strcmp(base, "pom.xml") != 0)
            continue;
        rooted(c, path, sizeof path, rel);
        if (!(t = read_small(path)))
            continue;
        c->jm = xrealloc(c->jm, (c->njm + 1) * sizeof *c->jm);
        m = &c->jm[c->njm++];
        memset(m, 0, sizeof *m);
        m->dir = xstrndup(rel, (size_t)(base - rel));          /* "core/" or "" */
        m->gradle = gradle;
        sbuf_adds(&deps, " ");
        sbuf_adds(&tdeps, " ");
        if (gradle) {
            /* a Gradle project is named after its folder */
            const char *d = m->dir, *e = d + strlen(d), *b;
            SBuf nm = SBUF_INIT;

            if (e > d)
                e--;
            for (b = e; b > d && b[-1] != '/'; b--)
                ;
            {
                /* a folder settings.gradle gives another name */
                char key[PATH_MAX + 4];
                const char *hit;

                snprintf(key, sizeof key, " %s=", m->dir);
                if (m->dir[0] && (hit = strstr(map.p, key)) != NULL) {
                    const char *v = hit + strlen(key);

                    sbuf_add(&nm, v, strcspn(v, " "));
                } else {
                    jm_norm(b, (size_t)(e - b), &nm);
                }
            }
            sbuf_add(&nm, "", 1);
            m->name = xstrdup(nm.p);
            m->parent = xstrdup("");
            sbuf_free(&nm);
            jm_gradle(t, &deps, &tdeps);
        } else {
            jm_maven(m, t, &deps, &tdeps);
        }
        sbuf_add(&deps, "", 1);
        sbuf_add(&tdeps, "", 1);
        m->deps = xstrdup(deps.p);
        m->tdeps = xstrdup(tdeps.p);
        sbuf_free(&deps);
        sbuf_free(&tdeps);
        free(t);
    }
    sbuf_free(&map);
}

/* The module of a file of the project: the deepest one whose folder holds it; -1 if none. */
static long java_module_of(const SymCache *c, const char *rel)
{
    size_t i, best_len = 0;
    long best = -1;

    for (i = 0; i < c->njm; i++) {
        size_t dl = strlen(c->jm[i].dir);

        if (strncmp(rel, c->jm[i].dir, dl) == 0 && (best < 0 || dl > best_len)) {
            best = (long)i;
            best_len = dl;
        }
    }
    return best;
}

/* Module k depends on the module called want (" name "): through its own dependencies (those of
 * scope test too in a test), its Maven parents' ones, or (Gradle) the root build's, which apply
 * to every project. */
static int jm_depends(const SymCache *c, size_t k, const char *want, int test)
{
    size_t depth, i;
    long cur = (long)k;

    for (depth = 0; cur >= 0 && depth < 8; depth++) {
        const struct JMod *m = &c->jm[cur];
        long next = -1;

        if (strstr(m->deps, want) || (test && strstr(m->tdeps, want)))
            return 1;
        if (m->parent[0]) {
            SBuf pn = SBUF_INIT;

            jm_norm(m->parent, strlen(m->parent), &pn);
            sbuf_add(&pn, "", 1);
            for (i = 0; i < c->njm; i++)
                if ((long)i != cur && !c->jm[i].gradle && strcmp(c->jm[i].name, pn.p) == 0)
                    next = (long)i;
            sbuf_free(&pn);
        }
        cur = next;
    }
    if (c->jm[k].gradle)
        for (i = 0; i < c->njm; i++)
            if (c->jm[i].gradle && !c->jm[i].dir[0] && i != k &&
                (strstr(c->jm[i].deps, want) || (test && strstr(c->jm[i].tdeps, want))))
                return 1;
    return 0;
}

/* Marks the modules that module m reaches through its dependencies (and itself). */
static void java_reach(SymCache *c, long m, int test)
{
    size_t i, changed = 1;

    for (i = 0; i < c->njm; i++)
        c->jm[i].ok = (long)i == m;
    while (changed) {
        changed = 0;
        for (i = 0; i < c->njm; i++) {
            size_t k;
            char want[PM_NAME + 2];

            if (c->jm[i].ok || !c->jm[i].name[0])
                continue;
            snprintf(want, sizeof want, " %s ", c->jm[i].name);
            for (k = 0; k < c->njm; k++)
                if (c->jm[k].ok && jm_depends(c, k, want, test && (long)k == m)) {
                    c->jm[i].ok = 1;
                    changed = 1;
                    break;
                }
        }
    }
}

#define JAVA_FILES_MAX 4000             /* Java files of the project looked at (read in the time budget) */

/* Java: the public types of the other packages of the project, with "com.acme.util.TextUtils"
 * for their import; those of cur's own package need none (they come through env_build). */
static void java_project(SymCache *c, Doc *cur, Env *e, HdrFn fn, void *ctx)
{
    char pkg[PM_PATH], path[PATH_MAX], spec[PM_PATH + PM_NAME + 2];
    size_t i, j, seen = 0;

    int in_test = cur->buf.path && strstr(cur->buf.path, "src/test/") != NULL;

    long mine = -1;

    java_package(&cur->buf, pkg, sizeof pkg);
    if (!ensure_files(c))
        return;
    /* a build of several modules: only those the file's module depends on */
    java_modules(c);
    if (c->njm > 1 && e->v[0]->key && strncmp(e->v[0]->key, c->root, strlen(c->root)) == 0) {
        const char *rel = e->v[0]->key + strlen(c->root);

        while (*rel == '/')
            rel++;
        if ((mine = java_module_of(c, rel)) >= 0)
            java_reach(c, mine, in_test);
    }
    for (i = 0; i < c->nfiles && seen < JAVA_FILES_MAX; i++) {
        struct Hdr *h;
        const char *real;

        if (strcmp(ext_of(c->files[i]), "java") != 0)
            continue;
        /* Maven and Gradle's tests: only for another test */
        if (!in_test && (strncmp(c->files[i], "src/test/", 9) == 0 || strstr(c->files[i], "/src/test/")))
            continue;
        if (mine >= 0) {
            long m = java_module_of(c, c->files[i]);

            if (m >= 0 && !c->jm[m].ok)
                continue;
        }
        seen++;
        /* the root is a real path and the walk enters no linked folder: no realpath for each file */
        rooted(c, path, sizeof path, c->files[i]);
        real = path;
        h = e->v[0]->key && strcmp(e->v[0]->key, real) == 0 ? NULL : hdr_get(c, real);
        for (j = 0; h && j < h->n; j++) {
            if (!h->v[j].ns || strcmp(h->v[j].ns, pkg) == 0)
                continue;               /* the default package cannot be imported */
            snprintf(spec, sizeof spec, "%s.%s", h->v[j].ns, h->v[j].name);
            fn(ctx, h->v[j].name, h->v[j].kind, h->v[j].sig, h->v[j].ret, spec);
        }
    }
}

/* "a/b/../c/" from the folder dir and a path written in a .csproj (..\\Core\\Core.csproj): the
 * folder of that file, relative to the root, with a final "/". */
static void cs_ref_dir(const char *dir, const char *inc, size_t il, char *out, size_t n)
{
    char t[PATH_MAX], *parts[128], *p;
    size_t np = 0, i, o = 0;

    snprintf(t, sizeof t, "%s%.*s", dir, (int)il, inc);
    for (p = t; *p; p++)
        if (*p == '\\')
            *p = '/';
    if ((p = strrchr(t, '/')) != NULL)
        p[1] = '\0';                        /* the folder of the .csproj */
    else
        t[0] = '\0';
    for (p = strtok(t, "/"); p && np < 128; p = strtok(NULL, "/")) {
        if (strcmp(p, ".") == 0)
            continue;
        if (strcmp(p, "..") == 0) {
            if (np)
                np--;
            continue;
        }
        parts[np++] = p;
    }
    out[0] = '\0';
    for (i = 0; i < np && o + strlen(parts[i]) + 2 < n; i++)
        o += (size_t)snprintf(out + o, n - o, "%s/", parts[i]);
}

/* The usings a .csproj or Directory.Build.props declares (<Using Include="Xunit" />, not those
 * with Remove), appended to us as " Xunit ". */
static void cs_item_usings(const char *t, SBuf *us)
{
    const char *p;

    for (p = strstr(t, "<Using "); p; p = strstr(p + 1, "<Using ")) {
        const char *a = strstr(p, "Include=\"");
        const char *gt = strchr(p, '>'), *z;

        if (!a || (gt && a > gt) || (z = strchr(a + 9, '"')) == NULL)
            continue;
        sbuf_add(us, a + 9, (size_t)(z - a - 9));
        sbuf_adds(us, " ");
    }
}

/* The global usings of a .cs file ("global using X;", not static nor aliases), appended to us. */
static void cs_global_usings(const char *t, SBuf *us)
{
    const char *p;

    for (p = strstr(t, "global using "); p; p = strstr(p + 13, "global using ")) {
        const char *q = p + 13, *z = q;

        if (strncmp(q, "static ", 7) == 0)
            continue;
        while (*z && *z != ';' && *z != ' ' && *z != '=')
            z++;
        if (*z == ';') {
            sbuf_add(us, q, (size_t)(z - q));
            sbuf_adds(us, " ");
        }
    }
}

static long cs_project_of(const SymCache *c, const char *rel);

/* C#: the projects (.csproj) with their implicit usings, their usings (<Using Include>, those of
 * the nearest Directory.Build.props above them, the global usings of their files whose name has
 * "Using") and the folders of the projects they reference. */
static void cs_projects(SymCache *c)
{
    size_t i, k;
    struct { char *dir, *usings; int implicit; } *props = NULL;
    size_t nprops = 0;

    if (c->cs_done)
        return;
    c->cs_done = 1;
    for (i = 0; i < c->nfiles; i++) {
        const char *rel = c->files[i], *base = strrchr(rel, '/');
        char path[PATH_MAX], *t, *p;
        SBuf refs = SBUF_INIT, us = SBUF_INIT;
        struct CsProj *m;

        base = base ? base + 1 : rel;
        if (strcmp(base, "Directory.Build.props") == 0 && nprops < 64) {
            rooted(c, path, sizeof path, rel);
            if ((t = read_small(path)) != NULL) {
                sbuf_adds(&us, " ");
                cs_item_usings(t, &us);
                sbuf_add(&us, "", 1);
                props = xrealloc(props, (nprops + 1) * sizeof *props);
                props[nprops].dir = xstrndup(rel, (size_t)(base - rel));
                props[nprops].usings = xstrdup(us.p);
                props[nprops++].implicit = strstr(t, "<ImplicitUsings>enable") != NULL ||
                                           strstr(t, "<ImplicitUsings>true") != NULL;
                sbuf_free(&us);
                free(t);
            }
            continue;
        }
        if (strcmp(ext_of(rel), "csproj") != 0 || c->ncsp >= 300)
            continue;
        rooted(c, path, sizeof path, rel);
        if (!(t = read_small(path)))
            continue;
        c->csp = xrealloc(c->csp, (c->ncsp + 1) * sizeof *c->csp);
        m = &c->csp[c->ncsp++];
        memset(m, 0, sizeof *m);
        m->dir = xstrndup(rel, (size_t)(base - rel));
        m->implicit = strstr(t, "<ImplicitUsings>enable") != NULL || strstr(t, "<ImplicitUsings>true") != NULL;
        if (strstr(t, "<ImplicitUsings>disable") || strstr(t, "<ImplicitUsings>false"))
            m->implicit = -1;               /* switched off here, whatever the props say */
        sbuf_adds(&refs, " ");
        sbuf_adds(&us, " ");
        for (p = strstr(t, "<ProjectReference"); p; p = strstr(p + 1, "<ProjectReference")) {
            char *a = strstr(p, "Include=\""), *z, d[PATH_MAX];

            if (!a || (z = strchr(a + 9, '"')) == NULL)
                continue;
            cs_ref_dir(m->dir, a + 9, (size_t)(z - a - 9), d, sizeof d);
            sbuf_adds(&refs, d);
            sbuf_adds(&refs, " ");
        }
        cs_item_usings(t, &us);
        sbuf_add(&refs, "", 1);
        sbuf_add(&us, "", 1);
        m->refs = xstrdup(refs.p);
        m->usings = xstrdup(us.p);
        sbuf_free(&refs);
        sbuf_free(&us);
        free(t);
    }
    /* the nearest Directory.Build.props above each project */
    for (k = 0; k < c->ncsp; k++) {
        struct CsProj *m = &c->csp[k];
        long best = -1;
        size_t bl = 0, j;

        for (j = 0; j < nprops; j++) {
            size_t dl = strlen(props[j].dir);

            if (strncmp(m->dir, props[j].dir, dl) == 0 && (best < 0 || dl >= bl)) {
                best = (long)j;
                bl = dl;
            }
        }
        if (best >= 0) {
            SBuf us = SBUF_INIT;

            if (!m->implicit && props[best].implicit)
                m->implicit = 1;
            sbuf_adds(&us, m->usings);
            sbuf_adds(&us, props[best].usings + 1);
            sbuf_add(&us, "", 1);
            free(m->usings);
            m->usings = xstrdup(us.p);
            sbuf_free(&us);
        }
        if (m->implicit < 0)
            m->implicit = 0;
    }
    for (k = 0; k < nprops; k++) {
        free(props[k].dir);
        free(props[k].usings);
    }
    free(props);
    /* the global usings of the files named after them, in the project that holds each */
    for (i = 0; i < c->nfiles; i++) {
        const char *rel = c->files[i], *base = strrchr(rel, '/');
        char path[PATH_MAX], *t;
        long pm;

        base = base ? base + 1 : rel;
        if (strcmp(ext_of(rel), "cs") != 0 || !strstr(base, "Using") || (pm = cs_project_of(c, rel)) < 0)
            continue;
        rooted(c, path, sizeof path, rel);
        if ((t = read_small(path)) != NULL) {
            SBuf us = SBUF_INIT;

            sbuf_adds(&us, c->csp[pm].usings);
            cs_global_usings(t, &us);
            sbuf_add(&us, "", 1);
            free(c->csp[pm].usings);
            c->csp[pm].usings = xstrdup(us.p);
            sbuf_free(&us);
            free(t);
        }
    }
    c->cs_glob = xstrdup(" ");
}

/* The project of a file: the deepest .csproj folder that holds it; -1 if none. */
static long cs_project_of(const SymCache *c, const char *rel)
{
    size_t i, bl = 0;
    long best = -1;

    for (i = 0; i < c->ncsp; i++) {
        size_t dl = strlen(c->csp[i].dir);

        if (strncmp(rel, c->csp[i].dir, dl) == 0 && (best < 0 || dl > bl)) {
            best = (long)i;
            bl = dl;
        }
    }
    return best;
}

/* Marks the projects m reaches through its references (and itself). */
static void cs_reach(SymCache *c, long m)
{
    size_t i, changed = 1;

    for (i = 0; i < c->ncsp; i++)
        c->csp[i].ok = (long)i == m;
    while (changed) {
        changed = 0;
        for (i = 0; i < c->ncsp; i++) {
            size_t k;
            char want[PATH_MAX + 2];

            if (c->csp[i].ok)
                continue;
            snprintf(want, sizeof want, " %s ", c->csp[i].dir);
            for (k = 0; k < c->ncsp; k++)
                if (c->csp[k].ok && strstr(c->csp[k].refs, want)) {
                    c->csp[i].ok = 1;
                    changed = 1;
                    break;
                }
        }
    }
}

/* The project (index) of cur, -1 if none; cur's path relative to the root in *rel. */
static long cs_cur_project(SymCache *c, const SymIndex *x, const char **rel)
{
    size_t rl = strlen(c->root);

    *rel = NULL;
    if (!x->key || strncmp(x->key, c->root, rl) != 0)
        return -1;
    *rel = x->key + rl;
    while (**rel == '/')
        (*rel)++;
    return cs_project_of(c, *rel);
}

/* C#: the types of the project's other files, with the namespace a using needs ("" when cur's
 * namespace or one around it holds them); from another project only the public ones of the
 * projects cur's one references, directly or not. */
static void cs_project(SymCache *c, Doc *cur, Env *e, HdrFn fn, void *ctx)
{
    char ns[PM_PATH], path[PATH_MAX];
    const char *rel;
    size_t i, j, seen = 0, nl;
    long mine;

    cs_namespace(&cur->buf, ns, sizeof ns);
    if (!ensure_files(c))
        return;
    cs_projects(c);
    if ((mine = cs_cur_project(c, e->v[0], &rel)) >= 0)
        cs_reach(c, mine);
    for (i = 0; i < c->nfiles && seen < JAVA_FILES_MAX; i++) {
        struct Hdr *h;
        long pm = -1;

        if (strcmp(ext_of(c->files[i]), "cs") != 0)
            continue;
        if (mine >= 0 && ((pm = cs_project_of(c, c->files[i])) >= 0 && !c->csp[pm].ok))
            continue;
        seen++;
        rooted(c, path, sizeof path, c->files[i]);
        h = e->v[0]->key && strcmp(e->v[0]->key, path) == 0 ? NULL : hdr_get(c, path);
        for (j = 0; h && j < h->n; j++) {
            const char *tns = h->v[j].ns ? h->v[j].ns : "";

            if (mine >= 0 && pm != mine && !h->v[j].def)
                continue;               /* internal to another project */
            nl = strlen(tns);
            /* the namespace of cur or one that holds it: no using */
            if (!nl || (strncmp(ns, tns, nl) == 0 && (ns[nl] == '\0' || ns[nl] == '.')))
                fn(ctx, h->v[j].name, h->v[j].kind, h->v[j].sig, h->v[j].ret, "");
            else
                fn(ctx, h->v[j].name, h->v[j].kind, h->v[j].sig, h->v[j].ret, tns);
        }
    }
}

typedef struct {
    const char *name;
    char *out;
    size_t n;
    int found;
} ClassSpec;

static void class_spec_cb(void *ctx, const char *name, int kind, const char *sig, const char *ret,
                          const char *spec)
{
    ClassSpec *k = ctx;

    (void)sig;
    (void)ret;
    if (k->found || kind != RULE_CLASS || strcmp(name, k->name) != 0)
        return;
    snprintf(k->out, k->n, "%s", spec);
    k->found = 1;
}

int sym_project_class(SymCache *c, Doc *const *docs, size_t ndocs, Doc *cur, const char *name, char *out,
                      size_t n)
{
    ClassSpec k;
    long long saved = c->deadline_us;

    k.name = name;
    k.out = out;
    k.n = n;
    k.found = 0;
    out[0] = '\0';
    c->deadline_us = 0;                 /* asked once, when a name is accepted */
    sym_project_symbols(c, docs, ndocs, cur, class_spec_cb, &k);
    c->deadline_us = saved;
    return k.found && out[0];
}

int sym_cs_using_known(SymCache *c, Doc *cur, const char *wanted)
{
    static const char implicit[] = " System System.Collections.Generic System.IO System.Linq "
                                   "System.Net.Http System.Threading System.Threading.Tasks ";
    char want[PM_PATH + 2], ns[PM_PATH];
    const char *rel;
    size_t nl;
    long mine;
    SymIndex *x;

    if (!wanted || !wanted[0])
        return 1;
    nl = strlen(wanted);
    x = index_of_doc(c, cur);
    snprintf(want, sizeof want, " %s ", wanted);
    cs_namespace(&cur->buf, ns, sizeof ns);
    if (strncmp(ns, wanted, nl) == 0 && (ns[nl] == '\0' || ns[nl] == '.'))
        return 1;                       /* the file's namespace, or one inside it */
    set_root(c, x->key);
    {
        /* asked once, when a name is accepted: the whole walk, whatever the budget */
        long long saved = c->deadline_us;
        size_t k;

        c->deadline_us = 0;
        for (k = 0; !ensure_files(c) && k < 100000; k++)
            ;
        c->deadline_us = saved;
    }
    cs_projects(c);
    if (c->cs_glob && strstr(c->cs_glob, want))
        return 1;
    if ((mine = cs_cur_project(c, x, &rel)) >= 0)
        return (c->csp[mine].implicit && strstr(implicit, want)) || strstr(c->csp[mine].usings, want);
    return 0;
}

void sym_project_symbols(SymCache *c, Doc *const *docs, size_t ndocs, Doc *cur, HdrFn fn, void *ctx)
{
    Env e;
    size_t i, j, k, seen = 0;
    const char *lang = syn_name(cur->syn);
    int cl = strcmp(lang, "C") == 0, js = strcmp(lang, "JavaScript") == 0 || strcmp(lang, "TypeScript") == 0;
    int py = strcmp(lang, "Python") == 0;
    int php = strcmp(lang, "PHP") == 0 || strcmp(lang, "PHP/HTML") == 0;
    int rs = strcmp(lang, "Rust") == 0, jv = strcmp(lang, "Java") == 0, cs = strcmp(lang, "C#") == 0;

    if (!cur->buf.path || (!cl && !js && !py && !php && !rs && !jv && !cs))
        return;
    env_build(c, docs, ndocs, cur, &e);
    if (!e.v[0]->key)
        return;
    if (rs) {
        rust_project(c, e.v[0]->key, fn, ctx);
        return;
    }
    if (jv) {
        java_project(c, cur, &e, fn, ctx);
        return;
    }
    if (cs) {
        cs_project(c, cur, &e, fn, ctx);
        return;
    }
    if (php) {
        php_project(c, &e, fn, ctx);
        return;
    }
    if (!ensure_files(c))
        return;
    for (i = 0; i < c->nfiles && seen < HDR_MAX; i++) {
        char path[PATH_MAX], *real, spec[PATH_MAX + 1];
        struct Hdr *h;
        int visible = 0;

        if (cl ? !is_header(c->files[i]) : py ? !is_py_module(c->files[i]) : !is_js_module(c->files[i]))
            continue;
        seen++;
        rooted(c, path, sizeof path, c->files[i]);
        real = sys_realpath(path, NULL);
        if (!real)
            continue;
        /* C: a header the file reaches needs nothing; JS: a module it imports may still lack the
         * name (import { a } from './m' and b is wanted), so only the file itself is left out */
        for (k = 0; k < (cl ? e.n : 1); k++)
            if (e.v[k]->key && strcmp(e.v[k]->key, real) == 0)
                visible = 1;
        /* C: included under a name the editor cannot resolve ("buffer.h" with -Isrc) */
        for (k = 0; cl && k < e.v[0]->ninc && !visible; k++) {
            const char *sp = e.v[0]->inc[k], *sb = strrchr(sp, '/'), *rb = strrchr(real, '/');

            if (sp[0] != ':' && strcmp(sb ? sb + 1 : sp, rb ? rb + 1 : real) == 0)
                visible = 1;
        }
        h = visible ? NULL : hdr_get(c, real);
        if (h && h->n) {
            if (cl)
                hdr_spec(e.v[0], real, spec, sizeof spec);
            else if (py)
                py_module_name(real, spec, sizeof spec);
            else
                js_spec(e.v[0], real, spec + 1, sizeof spec - 1);
            if (js)
                spec[0] = '=';              /* a default export is told by a leading "=" */
            for (j = 0; j < h->n; j++)
                fn(ctx, h->v[j].name, h->v[j].kind, h->v[j].sig, h->v[j].ret,
                   !js || h->v[j].def ? spec : spec + 1);
        }
        free(real);
    }
}

/* ---- calls, parameters and local variables ------------------------------ */

#define CALL_LINES 40
#define CALL_NOT " if while for foreach switch catch elif return and or not in else with until unless match "
#define CALL_DECLKW " function def fn func fun sub "
#define CALL_NOT_DECL \
    " return else goto case break continue delete throw typedef do if while switch sizeof " \
    "using namespace new not and or in extends implements "
#define CALL_QUAL \
    " const struct enum union unsigned signed volatile static final readonly public private " \
    "protected var register extern inline ref out in mut "

static int in_words(const char *list, const char *w, size_t n)
{
    size_t i = 0;

    while (list[i]) {
        size_t j;

        while (list[i] == ' ')
            i++;
        for (j = i; list[j] && list[j] != ' '; j++)
            ;
        if (j > i && j - i == n && memcmp(list + i, w, n) == 0)
            return 1;
        i = j;
    }
    return 0;
}

static size_t ident_back(const char *s, size_t end, size_t *start)
{
    size_t b = end;

    while (b > 0 && is_idc((unsigned char)s[b - 1]))
        b--;
    *start = b;
    return end - b;
}

static int cl_skip(const uint8_t *cl, size_t i)
{
    return cl && (cl[i] == SC_COMMENT || cl[i] == SC_STRING);
}

/* C: the name at ns is preceded by a type at the start of a statement ("static int foo(") */
static int c_decl_before(const char *s, size_t ns)
{
    size_t p = ns, ids = 0;

    for (;;) {
        size_t b, n;

        while (p > 0 && (is_blank(s[p - 1]) || s[p - 1] == '*' || s[p - 1] == '&'))
            p--;
        if (p == 0 || !is_idc((unsigned char)s[p - 1]))
            break;
        n = ident_back(s, p, &b);
        if (in_words(CALL_NOT_DECL, s + b, n))
            return 0;
        ids++;
        p = b;
    }
    return ids > 0 && (p == 0 || strchr(";{}", s[p - 1]) != NULL);
}

/* Is the word that ends the segment s[from, to) of a parameter list where a type goes? */
static int type_pos(const char *lang, const char *s, size_t from, size_t to)
{
    size_t i = from;
    int ids = 0, colon = 0, eq = 0, dollar = 0;
    long d = 0;

    while (i < to) {
        char c = s[i];

        if (is_idc((unsigned char)c)) {
            size_t b = i;

            while (i < to && is_idc((unsigned char)s[i]))
                i++;
            if (!in_words(CALL_QUAL, s + b, i - b))
                ids++;
            continue;
        }
        if (c == '(' || c == '[' || c == '<' || c == '{')
            d++;
        else if (c == ')' || c == ']' || c == '>' || c == '}')
            d--;
        else if (c == '$')
            dollar = 1;
        else if (c == '=' && d == 0)
            eq = 1;
        else if (c == ':' && d == 0)
            colon = 1;
        else if (c == '|' && d == 0)
            ids = 0;
        i++;
    }
    if (strncmp(lang, "PHP", 3) == 0 || strcmp(lang, "C") == 0)
        return ids == 0 && !eq && !dollar;
    return colon && !eq;
}

int sym_call_at(Syntax *syn, const Buffer *b, size_t y, size_t x, SymCall *o)
{
    long depth = 0;
    int commas = 0;
    size_t ly = y, lines, i = 0, seg_y = (size_t)-1, seg_x = 0, ns, ne, n, q, pb, pn;
    const char *lang, *s;

    memset(o, 0, sizeof *o);
    if (!syn || y >= b->nlines)
        return 0;
    lang = syn_name(syn);
    for (lines = 0; lines < CALL_LINES; lines++) {
        const Line *l = &b->lines[ly];
        const uint8_t *cl;

        syn_update(syn, (Buffer *)b, ly);
        cl = syn_classes(syn, b, ly);
        for (i = lines == 0 && x < l->len ? x : l->len; i > 0; i--) {
            char c = l->s[i - 1];

            if (cl_skip(cl, i - 1))
                continue;
            if (c == ')' || c == ']' || c == '}') {
                depth++;
            } else if (c == '(' || c == '[' || c == '{') {
                if (depth > 0)
                    depth--;
                else if (c == '(')
                    goto found;
                else
                    return 0;
            } else if (depth == 0 && c == ',') {
                if (commas++ == 0) {
                    seg_y = ly;
                    seg_x = i;
                }
            } else if (depth == 0 && c == ';') {
                return 0;
            }
        }
        if (ly == 0)
            return 0;
        ly--;
    }
    return 0;
found:
    s = b->lines[ly].s;
    o->y = ly;
    o->x = i - 1;
    o->arg = commas;
    ne = i - 1;
    while (ne > 0 && is_blank(s[ne - 1]))
        ne--;
    n = ident_back(s, ne, &ns);
    if (n == 0 || n >= PM_NAME || isdigit((unsigned char)s[ns]))
        goto params;
    if (in_words(CALL_DECLKW, s + ns, n)) {
        o->decl = 1;                    /* an anonymous function */
        goto params;
    }
    if (in_words(CALL_NOT, s + ns, n))
        goto params;
    memcpy(o->name, s + ns, n);
    o->name[n] = '\0';
    o->name_x = ns;
    q = ns;
    while (q > 0 && is_blank(s[q - 1]))
        q--;
    pn = q > 0 && is_idc((unsigned char)s[q - 1]) ? ident_back(s, q, &pb) : 0;
    if (pn && in_words(CALL_DECLKW, s + pb, pn))
        o->decl = 1;
    else if (pn == 3 && memcmp(s + pb, "new", 3) == 0)
        o->isnew = 1;
    else if (pn == 5 && memcmp(s + pb, "class", 5) == 0)
        o->name[0] = '\0';
    else if (strcmp(lang, "C") == 0 && c_decl_before(s, ns))
        o->decl = 1;
params:
    if (o->decl) {
        size_t sy = seg_y == (size_t)-1 ? ly : seg_y, sx = seg_y == (size_t)-1 ? o->x + 1 : seg_x;

        if (sy != y)
            sx = 0;
        if (y < b->nlines && sx <= x && x <= b->lines[y].len)
            o->typepos = type_pos(lang, b->lines[y].s, sx, x);
    }
    return 1;
}

int sym_param_span(const char *sig, int arg, size_t *from, size_t *to)
{
    size_t i, n = strlen(sig), start = 0, last = 0;
    int idx = 0;
    long d = 0;

    if (n == 0)
        return 0;
    for (i = 0; i <= n; i++) {
        char c = i < n ? sig[i] : ',';

        if (i < n && (c == '(' || c == '[' || c == '<' || c == '{'))
            d++;
        else if (i < n && (c == ')' || c == ']' || c == '}' ||
                           (c == '>' && i > 0 && sig[i - 1] != '-' && sig[i - 1] != '=')))
            d--;
        else if (c == ',' && d <= 0) {
            last = start;
            if (idx == arg)
                goto got;
            idx++;
            start = i + 1;
        }
    }
    /* more arguments than parameters: fine after a variadic one */
    if (strstr(sig + last, "...") == NULL && sig[last] != '*' && strstr(sig + last, " *") != sig + last)
        return 0;
    start = last;
    i = n;
got:
    while (start < i && sig[start] == ' ')
        start++;
    while (i > start && sig[i - 1] == ' ')
        i--;
    *from = start;
    *to = i;
    return i > start;
}

int sym_call_hint(SymCache *c, Doc *const *docs, size_t ndocs, Doc *cur, size_t y, size_t x,
                  char *out, size_t cap, size_t *hl_from, size_t *hl_to)
{
    SymCall call;
    Env e;
    FindCtx f;
    char t[PM_NAME];
    size_t from, to, pre;

    *hl_from = *hl_to = 0;
    if (!cur->syn || syn_rule_count(cur->syn) == 0 ||
        !sym_call_at(cur->syn, &cur->buf, y, x, &call) || !call.name[0] || call.decl)
        return 0;
    memset(&f, 0, sizeof f);
    f.name = call.name;
    env_build(c, docs, ndocs, cur, &e);
    if (call.isnew) {
        static const char *const ctors[] = { "__construct", "constructor", "__init__" };
        size_t k;

        for (k = 0; k < 3 && !f.found; k++) {
            f.name = ctors[k];
            env_members(&e, call.name, find_cb, &f, 0);
        }
    } else {
        size_t sep = sym_member_at(cur->syn, &cur->buf, call.y, call.name_x);

        if (sep != (size_t)-1) {
            env_alias(c, &e, cur, call.y, sep);
            resolve_chain(&e, cur, call.y, sep, t, sizeof t);
            if (t[0])
                env_members(&e, t, find_cb, &f, 0);
        } else {
            env_func_find(&e, &f);
        }
    }
    if (!f.found || (f.kind != RULE_FUNC && f.kind != RULE_METHOD))
        return 0;
    snprintf(out, cap, "%s(%s)", call.name, f.sig);
    pre = strlen(call.name) + 1;
    if (sym_param_span(f.sig, call.arg, &from, &to) && pre + to < cap) {
        *hl_from = pre + from;
        *hl_to = pre + to;
    }
    return 1;
}

/* ---- go to definition ------------------------------------------------------ */

typedef struct {
    const char *name;
    const char *sep;            /* between a class and its member, as the outline writes it */
    SymDef *v;
    size_t n, cap;
    int lib;                    /* the standard library has it */
} DefCtx;

static void def_add(DefCtx *d, const SymIndex *x, const Sym *s, const char *cls)
{
    size_t i;
    SymDef *o;

    for (i = 0; i < d->n; i++)
        if (d->v[i].y == s->y0 && d->v[i].buf == x->buf &&
            (d->v[i].path ? x->key && strcmp(d->v[i].path, x->key) == 0 : !x->key))
            return;
    if (d->n == d->cap) {
        d->cap = d->cap ? d->cap * 2 : 8;
        d->v = xrealloc(d->v, d->cap * sizeof *d->v);
    }
    o = &d->v[d->n++];
    if (cls && cls[0])
        snprintf(o->name, sizeof o->name, "%s%s%s", cls, d->sep, s->name);
    else
        snprintf(o->name, sizeof o->name, "%s", s->name);
    o->kind = s->kind;
    o->path = x->key ? xstrdup(x->key) : NULL;
    o->buf = x->buf;
    o->y = s->y0;
}

typedef struct {
    const char *name;
    int hit;
} LibHit;

static void lib_hit_cb(void *ctx, const char *name, size_t nl, const char *params, size_t pl,
                       const char *ret, size_t rl, int kind)
{
    LibHit *h = ctx;

    (void)params;
    (void)pl;
    (void)ret;
    (void)rl;
    (void)kind;
    if (nl == strlen(h->name) && memcmp(name, h->name, nl) == 0)
        h->hit = 1;
}

/* The member d->name of class cls, or of its base classes. Returns 1 if the class is known. */
static int def_members(const Env *e, const char *cls, DefCtx *d, int depth)
{
    size_t i, j, ci;
    int known = 0;

    if (depth > 8 || !cls[0])
        return 0;
    for (i = 0; i < e->n; i++) {
        const SymIndex *x = e->v[i];

        for (ci = 0; ci < x->n; ci++) {
            const Sym *c = &x->v[ci];

            if (c->kind != RULE_CLASS || strcmp(c->name, cls) != 0)
                continue;
            known = 1;
            for (j = ci + 1; j < x->n; j++) {
                const Sym *m = &x->v[j];

                if (m->owner != (long)ci)
                    continue;
                if (m->name[0] && strcmp(m->name, d->name) == 0)
                    def_add(d, x, m, cls);
                else if (!m->name[0] && strcmp(m->sig, "@see") == 0 && strcmp(m->ret, cls) != 0)
                    def_members(e, m->ret, d, depth + 1);
            }
            if (c->ret[0]) {
                char base[PM_NAME];

                norm_type(c->ret, base, sizeof base);
                if (strcmp(base, cls) != 0)
                    def_members(e, base, d, depth + 1);
            }
        }
    }
    /* Go: methods written in another file than their type */
    for (i = 0; i < e->n; i++)
        for (j = 0; j < e->v[i]->n; j++) {
            const Sym *s = &e->v[i]->v[j];

            if (s->kind == RULE_METHOD && s->owner < 0 && s->ret[0] == '\x01' &&
                strcmp(s->ret + 1, cls) == 0 && strcmp(s->name, d->name) == 0)
                def_add(d, e->v[i], s, cls);
        }
    for (i = 0; !d->n && i < e->nlib; i++)
        if (e->lib[i] && std_class(e->lib[i], cls, strlen(cls))) {
            LibHit h;

            h.name = d->name;
            h.hit = 0;
            std_members(e->lib[i], cls, strlen(cls), lib_hit_cb, &h);
            d->lib |= h.hit;
            known = 1;
        }
    return known;
}

/* The classes, functions and constants called d->name outside any class. */
static void def_globals(const Env *e, DefCtx *d, int classes_only)
{
    size_t i, j;

    for (i = 0; i < e->n; i++)
        for (j = 0; j < e->v[i]->n; j++) {
            const Sym *s = &e->v[i]->v[j];

            if (s->owner >= 0 || strcmp(s->name, d->name) != 0 || s->ret[0] == '\x01')
                continue;
            if (s->kind == RULE_CLASS ||
                (!classes_only && (s->kind == RULE_FUNC || s->kind == RULE_CONST)))
                def_add(d, e->v[i], s, NULL);
        }
    for (i = 0; !d->n && i < e->nlib; i++)
        if (e->lib[i]) {
            LibHit h;

            h.name = d->name;
            h.hit = std_class(e->lib[i], d->name, strlen(d->name));
            if (!h.hit && !classes_only)
                std_globals(e->lib[i], lib_hit_cb, &h);
            d->lib |= h.hit;
        }
}

/* C and C++: the source next to each header reached (buffer.h, buffer.c), where the bodies of
 * its functions are. */
static void env_sources(SymCache *c, Env *e)
{
    static const char *const src[] = { ".c", ".cc", ".cpp", ".cxx" };
    size_t i, n = e->n, k;

    for (i = 0; i < n; i++) {
        const char *key = e->v[i]->key, *dot;
        char p[PATH_MAX];

        if (!key || !(dot = strrchr(key, '.')) || strchr(dot, '/') ||
            (strcmp(dot, ".h") != 0 && strcmp(dot, ".hh") != 0 && strcmp(dot, ".hpp") != 0))
            continue;
        for (k = 0; k < 4; k++) {
            struct stat st;

            snprintf(p, sizeof p, "%.*s%s", (int)(dot - key), key, src[k]);
            if (stat(p, &st) == 0 && S_ISREG(st.st_mode)) {
                env_add(e, index_of_path(c, p), e->depth[i] + 1);
                break;
            }
        }
    }
}

/* Up to 8 lines from line y of a definition, joined (from the open buffer, else from disk). */
static void def_text(const SymDef *d, char *out, size_t cap)
{
    size_t k, n = 0;

    out[0] = '\0';
    if (d->buf) {
        for (k = d->y; k < d->buf->nlines && k < d->y + 8 && n + 1 < cap; k++) {
            const Line *l = &d->buf->lines[k];
            size_t m = l->len < cap - n - 2 ? l->len : cap - n - 2;

            memcpy(out + n, l->s, m);
            n += m;
            out[n++] = '\n';
        }
        out[n < cap ? n : cap - 1] = '\0';
    } else if (d->path) {
        FILE *f = fopen(d->path, "r");
        char line[1024];

        if (!f)
            return;
        for (k = 0; fgets(line, sizeof line, f) && k < d->y + 8; k++)
            if (k >= d->y && n + strlen(line) < cap) {
                memcpy(out + n, line, strlen(line) + 1);
                n += strlen(line);
            }
        fclose(f);
    }
}

/* C: a function declared but with no body here ("int f(int);"). */
static int def_is_proto(const SymDef *d)
{
    char t[2048];
    size_t i;
    int depth = 0;

    if (d->kind != RULE_FUNC && d->kind != RULE_METHOD)
        return 0;
    def_text(d, t, sizeof t);
    for (i = 0; t[i] == ' ' || t[i] == '\t'; i++)
        ;
    if (t[i] == '#')
        return 0;                       /* a macro */
    for (; t[i]; i++) {
        if (t[i] == '(')
            depth++;
        else if (t[i] == ')')
            depth--;
        else if (depth == 0 && t[i] == '{')
            return 0;
        else if (depth == 0 && t[i] == ';')
            return 1;
    }
    return 0;
}

void sym_defs_free(SymDef *v, size_t n)
{
    size_t i;

    for (i = 0; i < n; i++)
        free(v[i].path);
    free(v);
}

int sym_definition(SymCache *c, Doc *const *docs, size_t ndocs, Doc *cur, size_t y, size_t x,
                   SymDef **out, size_t *nout)
{
    const Line *l;
    const char *lang;
    size_t ws, we, sep;
    char name[PM_NAME], t[PM_NAME];
    Env e;
    DefCtx d;
    int cfam, jc;

    *out = NULL;
    *nout = 0;
    if (!cur->syn || syn_rule_count(cur->syn) == 0 || y >= cur->buf.nlines)
        return 0;
    l = &cur->buf.lines[y];
    ws = x < l->len ? x : l->len;
    if (!(ws < l->len && is_idc((unsigned char)l->s[ws])) &&
        !(ws > 0 && is_idc((unsigned char)l->s[ws - 1])))
        return 0;
    while (ws > 0 && is_idc((unsigned char)l->s[ws - 1]))
        ws--;
    for (we = ws; we < l->len && is_idc((unsigned char)l->s[we]); we++)
        ;
    if (we - ws >= PM_NAME || isdigit((unsigned char)l->s[ws]))
        return 0;
    put(name, sizeof name, l->s + ws, we - ws);
    lang = syn_name(cur->syn);
    cfam = strcmp(lang, "C") == 0;
    jc = strcmp(lang, "Java") == 0 || strcmp(lang, "C#") == 0;
    memset(&d, 0, sizeof d);
    d.name = name;
    d.sep = strncmp(lang, "PHP", 3) == 0 ? "::" : ".";
    env_build(c, docs, ndocs, cur, &e);
    sep = sym_member_at(cur->syn, &cur->buf, y, ws);
    t[0] = '\0';
    if (sep != (size_t)-1) {
        /* a member: in the class of the object, else in any class that has one so named */
        env_alias(c, &e, cur, y, sep);
        resolve_chain(&e, cur, y, sep, t, sizeof t);
        if (jc) {
            /* a type whose file is not loaded yet: its file is Name.java, Name.cs */
            char w[PM_NAME], *f;
            size_t st = sep;

            while (st > 0 && is_idc((unsigned char)l->s[st - 1]))
                st--;
            if (t[0])
                put(w, sizeof w, t, strlen(t));
            else
                put(w, sizeof w, l->s + st, sep - st);
            if (isupper((unsigned char)w[0]) && !env_has_class(&e, w) &&
                (f = find_class_file(c, w, lang[0] == 'C' ? "cs" : "java")) != NULL) {
                size_t k = e.n;

                env_add(&e, index_of_path(c, f), 1);
                free(f);
                for (; k < e.n; k++)
                    env_includes(c, &e, k);
                if (!t[0])
                    put(t, sizeof t, w, strlen(w));
            }
        }
        if (t[0])
            def_members(&e, t, &d, 0);
        if (!d.n && !d.lib) {
            size_t i, j;

            for (i = 0; i < e.n; i++)
                for (j = 0; j < e.v[i]->n; j++) {
                    const Sym *s = &e.v[i]->v[j];
                    const char *cls = s->owner >= 0 && (size_t)s->owner < e.v[i]->n
                                          ? e.v[i]->v[s->owner].name
                                          : s->ret[0] == '\x01' ? s->ret + 1 : NULL;

                    if (cls && strcmp(s->name, name) == 0 && s->kind != RULE_VAR)
                        def_add(&d, e.v[i], s, cls);
                }
        }
    } else {
        int dollar = ws > 0 && l->s[ws - 1] == '$';
        const Sym *ec;

        if (cfam)
            env_sources(c, &e);
        if (!dollar)
            def_globals(&e, &d, 0);
        /* a method of the class the cursor is in, called without the object (Java, C++) */
        if (!d.n && !d.lib && !dollar && (ec = enclosing_class(&e, y)) != NULL)
            def_members(&e, ec->name, &d, 0);
        /* an instance: the class of the object */
        if (!d.n && !d.lib) {
            resolve_chain(&e, cur, y, we, t, sizeof t);
            if (t[0] && strcmp(t, name) != 0) {
                char *f;

                d.name = t;
                if (jc && !env_has_class(&e, t) &&
                    (f = find_class_file(c, t, lang[0] == 'C' ? "cs" : "java")) != NULL) {
                    env_add(&e, index_of_path(c, f), 1);
                    free(f);
                }
                def_globals(&e, &d, 1);
            }
        }
    }
    if (cfam && d.n > 1) {
        /* a body wins over its prototypes */
        size_t i, k = 0, bodies = 0;
        int *proto = xmalloc(d.n * sizeof *proto);

        for (i = 0; i < d.n; i++) {
            proto[i] = def_is_proto(&d.v[i]);
            bodies += !proto[i];
        }
        for (i = 0; i < d.n; i++) {
            if (bodies && proto[i])
                free(d.v[i].path);
            else
                d.v[k++] = d.v[i];
        }
        d.n = k;
        free(proto);
    }
    *out = d.v;
    *nout = d.n;
    return d.n ? (int)d.n : d.lib ? -1 : 0;
}

/* -- local variables -- */

static int lang_family(const char *n)
{
    if (strncmp(n, "PHP", 3) == 0)
        return 1;
    if (strcmp(n, "Python") == 0)
        return 2;
    if (strcmp(n, "JavaScript") == 0 || strcmp(n, "TypeScript") == 0)
        return 3;
    return strcmp(n, "C") == 0 ? 4 : 0;
}

static void local_emit(SymFn fn, void *ctx, const char *w, size_t n)
{
    char name[PM_NAME];

    if (n == 0 || n >= PM_NAME || isdigit((unsigned char)w[0]) || in_words(" self this cls void ", w, n))
        return;
    put(name, sizeof name, w, n);
    fn(ctx, name, RULE_VAR, "", "", 0);
}

/* The names in a parameter list ("int a, char *b", "$x = 1, Foo $y", "a, b: int = 3"). */
static void local_params(const char *sig, int fam, SymFn fn, void *ctx)
{
    size_t i = 0, n = strlen(sig);

    while (i <= n) {
        size_t j = i, e, b, k;
        long d = 0;
        int paren = 0;
        size_t eq = (size_t)-1, colon = (size_t)-1;

        while (j < n && !(sig[j] == ',' && d <= 0)) {
            char c = sig[j];

            if (c == '(' || c == '[' || c == '<' || c == '{')
                d++;
            else if (c == ')' || c == ']' || c == '>' || c == '}')
                d--;
            if (c == '(' && fam == 4)
                paren = 1;
            if (d == 0 && c == '=' && eq == (size_t)-1)
                eq = j;
            else if (d == 0 && c == ':' && colon == (size_t)-1 && eq == (size_t)-1)
                colon = j;
            j++;
        }
        e = eq != (size_t)-1 ? eq : colon != (size_t)-1 ? colon : j;
        for (k = i; k < e; k++)
            if (sig[k] == '[') {
                e = k;
                break;
            }
        while (e > i && (is_blank(sig[e - 1]) || sig[e - 1] == '?'))
            e--;
        if (!paren && ident_back(sig, e, &b) > 0) {
            size_t p = b;

            while (p > i && (is_blank(sig[p - 1]) || sig[p - 1] == '*' || sig[p - 1] == '&'))
                p--;
            /* C: a lone "int" is an unnamed parameter */
            if (fam != 4 || (p > i && is_idc((unsigned char)sig[p - 1])))
                local_emit(fn, ctx, sig + b, e - b);
        }
        i = j + 1;
    }
}

/* C: a declaration "type [*] name" at the start of a statement; returns where to go on. */
static size_t c_stmt(const char *s, size_t i, size_t lim, const uint8_t *cl, SymFn fn, void *ctx)
{
    size_t p = i, ids = 0, lb = 0, ln = 0;

    for (;;) {
        while (p < lim && is_blank(s[p]))
            p++;
        if (p >= lim)
            break;
        if (is_idc((unsigned char)s[p])) {
            size_t b = p;

            while (p < lim && is_idc((unsigned char)s[p]))
                p++;
            if (in_words(CALL_NOT_DECL, s + b, p - b))
                return p;
            ids++;
            lb = b;
            ln = p - b;
        } else if (ids > 0 && (s[p] == '*' || s[p] == '&')) {
            p++;
        } else if (ids > 0 && p + 1 < lim && s[p] == ':' && s[p + 1] == ':') {
            p += 2;
        } else if (ids > 0 && s[p] == '<') {
            int d = 0;

            for (; p < lim; p++) {
                d += s[p] == '<';
                d -= s[p] == '>';
                if (d == 0) {
                    p++;
                    break;
                }
            }
        } else {
            break;
        }
    }
    if (ids >= 2 && p < lim && strchr("=;,[)", s[p]) && !cl_skip(cl, p)) {
        local_emit(fn, ctx, s + lb, ln);
        /* int a, *b, c; */
        while (s[p] == ',' && p < lim) {
            size_t b;

            p++;
            while (p < lim && (is_blank(s[p]) || s[p] == '*'))
                p++;
            b = p;
            while (p < lim && is_idc((unsigned char)s[p]))
                p++;
            if (p == b || p >= lim || !strchr("=;,[", s[p]))
                break;
            local_emit(fn, ctx, s + b, p - b);
        }
    }
    return p > i ? p : i + 1;
}

static void local_line(int fam, const char *s, size_t lim, const uint8_t *cl, SymFn fn, void *ctx)
{
    size_t i = 0;
    int start = 1;              /* C: at the start of a statement */

    while (i < lim) {
        size_t b, j;

        if (cl_skip(cl, i) || is_blank(s[i])) {
            i++;
            continue;
        }
        if (fam == 1) {
            if (s[i] == '$' && i + 1 < lim && is_idc((unsigned char)s[i + 1])) {
                for (j = i + 1; j < lim && is_idc((unsigned char)s[j]); j++)
                    ;
                local_emit(fn, ctx, s + i + 1, j - i - 1);
                i = j;
            } else {
                i++;
            }
            continue;
        }
        if (!is_idc((unsigned char)s[i]) || (i > 0 && is_idc((unsigned char)s[i - 1]))) {
            if (fam == 4 && start == 0 && (s[i] == ';' || s[i] == '{' || s[i] == '}'))
                start = 1;
            i++;
            continue;
        }
        b = i;
        for (j = i; j < lim && is_idc((unsigned char)s[j]); j++)
            ;
        i = j;
        if (fam == 4) {
            if (j - b == 3 && memcmp(s + b, "for", 3) == 0) {
                while (i < lim && is_blank(s[i]))
                    i++;
                if (i < lim && s[i] == '(') {
                    i++;
                    start = 1;
                }
                continue;
            }
            if (start) {
                i = c_stmt(s, b, lim, cl, fn, ctx);
                start = 0;
            }
            continue;
        }
        if ((fam == 3 && (in_words(" let const var ", s + b, j - b))) ||
            ((fam == 2 || fam == 3) && j - b == 2 && memcmp(s + b, "as", 2) == 0)) {
            size_t p = j;

            while (p < lim && is_blank(s[p]))
                p++;
            for (j = p; j < lim && is_idc((unsigned char)s[j]); j++)
                ;
            local_emit(fn, ctx, s + p, j - p);
            i = j;
        } else if (fam == 2 && j - b == 3 && memcmp(s + b, "for", 3) == 0) {
            size_t p = j;

            for (;;) {
                while (p < lim && (is_blank(s[p]) || s[p] == ',' || s[p] == '('))
                    p++;
                for (j = p; j < lim && is_idc((unsigned char)s[j]); j++)
                    ;
                if (j == p || (j - p == 2 && memcmp(s + p, "in", 2) == 0))
                    break;
                local_emit(fn, ctx, s + p, j - p);
                p = j;
            }
            i = p;
        } else if (fam == 2) {
            /* a target at the start of the line: "a, b = ...", "x: int = ..." */
            size_t k = 0, p = b, lead = 0;
            size_t nb[4], nl[4];

            while (lead < b && is_blank(s[lead]))
                lead++;
            if (lead != b)
                continue;
            for (;;) {
                size_t e = p;

                while (e < lim && is_idc((unsigned char)s[e]))
                    e++;
                if (e == p || k >= 4)
                    break;
                nb[k] = p;
                nl[k++] = e - p;
                p = e;
                while (p < lim && is_blank(s[p]))
                    p++;
                if (p < lim && s[p] == ',') {
                    p++;
                    while (p < lim && is_blank(s[p]))
                        p++;
                    continue;
                }
                break;
            }
            if (k == 0 || k > 4)
                continue;
            if (p < lim && s[p] == ':' && k == 1) {
                size_t q;

                for (q = p; q < lim; q++)
                    if (s[q] == '=' && (q + 1 >= lim || s[q + 1] != '=') && s[q - 1] != '=')
                        break;
                if (q >= lim)
                    continue;
            } else if (!(p < lim && s[p] == '=' && (p + 1 >= lim || s[p + 1] != '='))) {
                continue;
            }
            for (j = 0; j < k; j++)
                local_emit(fn, ctx, s + nb[j], nl[j]);
        }
    }
}

static const Sym *enclosing_func(const SymIndex *x, size_t y)
{
    const Sym *best = NULL;
    size_t i;

    for (i = 0; i < x->n; i++)
        if ((x->v[i].kind == RULE_FUNC || x->v[i].kind == RULE_METHOD) && x->v[i].name[0] &&
            x->v[i].y0 <= y && (!best || x->v[i].y0 >= best->y0))
            best = &x->v[i];
    return best;
}

/* Has the function declared at line y0 already ended above line y? */
static int func_ended(Syntax *syn, const Buffer *b, size_t y0, size_t y)
{
    size_t k, i, d0 = 0;
    long depth = 0;
    int opened = 0;

    if (y - y0 > 3000)
        return 0;
    if (syn_indent_scope(syn)) {
        while (d0 < b->lines[y0].len && is_blank(b->lines[y0].s[d0]))
            d0++;
        for (k = y0 + 1; k <= y; k++) {
            const Line *l = &b->lines[k];
            size_t ind = 0;

            while (ind < l->len && is_blank(l->s[ind]))
                ind++;
            if (ind == l->len || l->s[ind] == ')' || l->s[ind] == ']')
                continue;
            if (ind <= d0)
                return 1;
        }
        return 0;
    }
    for (k = y0; k < y; k++) {
        const Line *l = &b->lines[k];
        const uint8_t *cl;

        syn_update(syn, (Buffer *)b, k);
        cl = syn_classes(syn, b, k);
        for (i = 0; i < l->len; i++) {
            if (cl_skip(cl, i))
                continue;
            if (l->s[i] == '{') {
                depth++;
                opened = 1;
            } else if (l->s[i] == '}') {
                depth--;
                if (opened && depth <= 0)
                    return 1;
            } else if (l->s[i] == ';' && !opened && depth == 0) {
                return 1;           /* a prototype: no body */
            }
        }
    }
    return 0;
}

void sym_locals(SymCache *c, Doc *cur, size_t y, size_t xlimit, SymFn fn, void *ctx)
{
    const SymIndex *x;
    const Sym *f;
    Syntax *syn = cur->syn;
    int fam;
    size_t k;

    if (!syn || y >= cur->buf.nlines)
        return;
    fam = lang_family(syn_name(syn));
    if (!fam)
        return;
    x = index_of_doc(c, cur);
    f = enclosing_func(x, y);
    if (!f || f->y0 >= cur->buf.nlines || func_ended(syn, &cur->buf, f->y0, y))
        return;
    local_params(f->sig, fam, fn, ctx);
    for (k = f->y0; k <= y; k++) {
        const Line *l = &cur->buf.lines[k];
        const uint8_t *cl;

        syn_update(syn, &cur->buf, k);
        cl = syn_classes(syn, &cur->buf, k);
        local_line(fam, l->s, k == y && xlimit < l->len ? xlimit : l->len, cl, fn, ctx);
    }
}

/* ---- outline of a file --------------------------------------------------- */

typedef struct {
    const Sym *s;
    size_t y, x;
} OutRow;

static int out_cmp(const void *pa, const void *pb)
{
    const OutRow *a = pa, *b = pb;

    if (a->y != b->y)
        return a->y < b->y ? -1 : 1;
    return a->x < b->x ? -1 : a->x > b->x;
}

/* Where the name of s starts on its line, as a whole word; (size_t)-1 if it is not there as
 * code (a member made up by a doc comment, or reached through an object: "$this->x = "). */
static size_t name_pos(Syntax *syn, const Buffer *b, const Sym *s)
{
    const Line *l;
    const uint8_t *cl;
    size_t n = strlen(s->name), i;

    if (s->y0 >= b->nlines || n == 0)
        return (size_t)-1;
    l = &b->lines[s->y0];
    syn_update(syn, (Buffer *)b, s->y0);
    cl = syn_classes(syn, b, s->y0);
    for (i = 0; i + n <= l->len; i++) {
        if (memcmp(l->s + i, s->name, n) != 0 || (i > 0 && is_idc((unsigned char)l->s[i - 1])) ||
            (i + n < l->len && is_idc((unsigned char)l->s[i + n])))
            continue;
        if (cl_skip(cl, i))
            continue;
        if (s->kind == RULE_PROP && i > 0 && (l->s[i - 1] == '>' || l->s[i - 1] == '.'))
            return (size_t)-1;
        return i;
    }
    return (size_t)-1;
}

/* The name of s as the outline shows it: members after their class ("Class::m" in PHP). */
static void qualified(Doc *cur, const SymIndex *x, const Sym *s, char *q, size_t cap)
{
    const char *sep = strncmp(syn_name(cur->syn), "PHP", 3) == 0 ? "::" : ".";

    if (s->owner >= 0 && (size_t)s->owner < x->n && x->v[s->owner].name[0])
        snprintf(q, cap, "%s%s%s", x->v[s->owner].name, sep, s->name);
    else if (s->kind == RULE_METHOD && s->ret[0] == '\x01')
        snprintf(q, cap, "%s%s%s", s->ret + 1, sep, s->name);    /* its type is elsewhere */
    else
        snprintf(q, cap, "%s", s->name);
}

int sym_outline(SymCache *c, Doc *cur, OutlineFn fn, void *ctx)
{
    const SymIndex *x;
    OutRow *rows;
    size_t i, n = 0;

    if (!cur->syn || syn_rule_count(cur->syn) == 0)
        return 0;
    x = index_of_doc(c, cur);
    rows = xmalloc((x->n + 1) * sizeof *rows);
    for (i = 0; i < x->n; i++) {
        const Sym *s = &x->v[i];
        size_t col;

        if (!s->name[0] || s->kind == RULE_VAR)
            continue;
        col = name_pos(cur->syn, &cur->buf, s);
        if (col == (size_t)-1)
            continue;
        rows[n].s = s;
        rows[n].y = s->y0;
        rows[n].x = col;
        n++;
    }
    qsort(rows, n, sizeof *rows, out_cmp);
    for (i = 0; i < n; i++) {
        const Sym *s = rows[i].s;
        char q[2 * PM_NAME + 4];

        qualified(cur, x, s, q, sizeof q);
        fn(ctx, s->kind, q, s->sig, rows[i].y, rows[i].x);
    }
    free(rows);
    return (int)n;
}

#define SCOPE_FUNC_MAX 3000     /* longer functions are not followed to their end */

void sym_scope_at(SymCache *c, Doc *cur, size_t y, char *out, size_t cap)
{
    const SymIndex *x;
    const Sym *best = NULL;
    size_t i, tries = 0, below = (size_t)-1;

    if (cap)
        out[0] = '\0';
    if (!cur->syn || syn_rule_count(cur->syn) == 0 || y >= cur->buf.nlines)
        return;
    x = index_of_doc(c, cur);
    /* the nearest function above that has not ended yet, going outwards (nested functions) */
    while (!best && tries++ < 8) {
        const Sym *f = NULL;

        for (i = 0; i < x->n; i++) {
            const Sym *s = &x->v[i];

            if ((s->kind == RULE_FUNC || s->kind == RULE_METHOD) && s->name[0] && s->y0 <= y &&
                (below == (size_t)-1 || s->y0 < below) && (!f || s->y0 >= f->y0))
                f = s;
        }
        if (!f)
            break;
        below = f->y0;
        if (y - f->y0 <= SCOPE_FUNC_MAX && name_pos(cur->syn, &cur->buf, f) != (size_t)-1 &&
            !func_ended(cur->syn, &cur->buf, f->y0, y))
            best = f;
    }
    /* outside any function: the innermost class whose block holds the line */
    if (!best) {
        for (i = 0; i < x->n; i++) {
            const Sym *s = &x->v[i];

            if (s->kind == RULE_CLASS && s->name[0] && s->y0 <= y && y <= s->y1 &&
                (!best || s->y0 >= best->y0))
                best = s;
        }
    }
    if (best)
        qualified(cur, x, best, out, cap);
}

/* ---- the variables of the project's .env files ------------------------------ */

/* The names a .env file defines (NAME=..., export NAME=...), each reported once with the file. */
static void env_file_keys(const char *path, const char *shown, EnvFn fn, void *ctx, SBuf *seen)
{
    FILE *f = fopen(path, "r");
    char line[1024];

    if (!f)
        return;
    while (fgets(line, sizeof line, f)) {
        char *p = line, *e, want[PM_NAME + 2];

        while (*p == ' ' || *p == '\t')
            p++;
        if (strncmp(p, "export ", 7) == 0)
            for (p += 7; *p == ' ' || *p == '\t'; p++)
                ;
        for (e = p; is_idc((unsigned char)*e) || *e == '.' || *e == '-'; e++)
            ;
        if (e == p || (size_t)(e - p) >= PM_NAME || isdigit((unsigned char)*p))
            continue;
        while (*e == ' ' || *e == '\t')
            e++;
        if (*e != '=')
            continue;
        *strpbrk(p, " \t=") = '\0';
        snprintf(want, sizeof want, " %.*s ", PM_NAME - 1, p);
        if (seen->p && strstr(seen->p, want))
            continue;
        sbuf_adds(seen, want + 1);
        sbuf_add(seen, "", 1);              /* kept NUL-terminated for strstr */
        seen->len--;
        fn(ctx, p, shown);
    }
    fclose(f);
}

void sym_env_keys(SymCache *c, Doc *cur, EnvFn fn, void *ctx)
{
    char dir[PATH_MAX], *sl;
    const char *root;
    SBuf seen = SBUF_INIT;
    int up;

    if (!cur->buf.path || !sys_realpath(cur->buf.path, dir))
        return;
    set_root(c, dir);
    root = c->root;
    sbuf_adds(&seen, " ");
    sbuf_add(&seen, "", 1);
    seen.len--;
    /* the folder of the file, then those above it up to the project's root */
    for (up = 0; up < 12 && (sl = strrchr(dir, '/')) != NULL; up++) {
        DIR *d;
        struct dirent *de;
        char *names[32];
        size_t nn = 0, i;

        *sl = '\0';
        if ((d = opendir(dir[0] ? dir : "/")) != NULL) {
            while ((de = readdir(d)) != NULL && nn < 32) {
                const char *n = de->d_name;
                size_t l = strlen(n);

                /* .env, .env.local, .env.example ...; not a backup (.env.php, .env~) */
                if (strncmp(n, ".env", 4) == 0 && (l == 4 || (n[4] == '.' && n[l - 1] != '~' &&
                                                                strcmp(n + l - 4, ".php") != 0)))
                    names[nn++] = xstrdup(n);
            }
            closedir(d);
        }
        /* .env first, then the others by name: the same order every time */
        for (i = 0; i < nn; i++) {
            size_t j, best = i;

            for (j = i + 1; j < nn; j++)
                if (strcmp(names[j], names[best]) < 0)
                    best = j;
            if (best != i) {
                char *t = names[i];

                names[i] = names[best];
                names[best] = t;
            }
        }
        for (i = 0; i < nn; i++) {
            char path[PATH_MAX + 64];

            snprintf(path, sizeof path, "%s/%s", dir, names[i]);
            env_file_keys(path, names[i], fn, ctx, &seen);
            free(names[i]);
        }
        if (!root[0] || strcmp(dir, root) == 0 || !dir[0])
            break;
    }
    sbuf_free(&seen);
}
