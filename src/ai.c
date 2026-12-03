#include "ai.h"

#include <stdlib.h>
#include <string.h>

/* The LCS of the changed lines is computed only up to this many cells; beyond, the whole middle
 * is shown removed and added. */
#define AI_DIFF_CELLS 4000000u

typedef struct {
    const char *s;
    size_t n;
} Ln;

/* The lines of s, without their '\n'; a final '\n' starts no line. */
static size_t split(const char *s, size_t n, Ln **out)
{
    size_t i, start = 0, k = 0, cap = 16;
    Ln *v = xmalloc(cap * sizeof *v);

    for (i = 0; i <= n; i++) {
        if (i < n && s[i] != '\n')
            continue;
        if (i == n && start == n && (n == 0 || s[n - 1] == '\n'))
            break;
        if (k == cap) {
            cap *= 2;
            v = xrealloc(v, cap * sizeof *v);
        }
        v[k].s = s + start;
        v[k].n = i - start;
        k++;
        start = i + 1;
    }
    *out = v;
    return k;
}

static int fence(const char *s, size_t n)
{
    while (n > 0 && (*s == ' ' || *s == '\t')) {
        s++;
        n--;
    }
    return n >= 3 && memcmp(s, "```", 3) == 0;
}

/* Lines a..b (0-based, b excluded) of the text, at most max bytes. */
static void add_lines(SBuf *o, const Ln *l, size_t a, size_t b, size_t max)
{
    size_t i, used = 0;

    for (i = a; i < b; i++) {
        if (used + l[i].n + 1 > max) {
            sbuf_adds(o, "[...]\n");
            break;
        }
        sbuf_add(o, l[i].s, l[i].n);
        sbuf_add(o, "\n", 1);
        used += l[i].n + 1;
    }
}

void ai_prompt(const AiReq *r, SBuf *o)
{
    Ln *l;
    size_t nl = split(r->text, r->n, &l), a = 0, b = nl, ctx = r->ctx ? r->ctx : AI_CONTEXT_LINES;

    sbuf_adds(o, "You are the coding assistant of a text editor.\n");
    if (r->conv) {
        sbuf_adds(o, "Answer the last message of the user. Put code in Markdown code blocks.\n");
        sbuf_addf(o, "Answer in this language: %s.\n", r->ui && *r->ui ? r->ui : "English");
    } else {
        sbuf_adds(o, "Rewrite the PART of the file below as the instruction asks. Reply with the "
                     "new text of the PART only, inside one Markdown code block, with no "
                     "explanation. Keep the style and the indentation of the file.\n\n");
        sbuf_addf(o, "Instruction: %s\n", r->instr ? r->instr : "");
    }
    if (r->name && *r->name)
        sbuf_addf(o, "File: %s%s%s%s\n", r->name, r->lang && *r->lang ? " (" : "",
                  r->lang ? r->lang : "", r->lang && *r->lang ? ")" : "");
    if (nl > ctx) {
        /* the lines around the part */
        size_t mid = r->part ? (r->y0 + r->y1) / 2 : 0;

        a = mid > ctx / 2 ? mid - ctx / 2 : 0;
        if (a + ctx > nl)
            a = nl - ctx;
        b = a + ctx;
    }
    if (nl > 0) {
        sbuf_addf(o, "\n=== FILE (lines %zu-%zu of %zu) ===\n", a + 1, b, nl);
        add_lines(o, l, a, b, AI_FILE_MAX);
        sbuf_adds(o, "=== END FILE ===\n");
    }
    if (r->part) {
        sbuf_addf(o, "\n=== %s (lines %zu-%zu) ===\n", r->conv ? "SELECTION" : "PART",
                  r->y0 + 1, r->y1 + 1);
        sbuf_add(o, r->part, r->pn);
        if (r->pn == 0 || r->part[r->pn - 1] != '\n')
            sbuf_add(o, "\n", 1);
        sbuf_addf(o, "=== END %s ===\n", r->conv ? "SELECTION" : "PART");
    }
    if (r->conv) {
        sbuf_adds(o, "\n=== CONVERSATION ===\n");
        sbuf_adds(o, r->conv);
        sbuf_addf(o, "User: %s\n=== END CONVERSATION ===\n", r->instr ? r->instr : "");
    }
    free(l);
}

char *ai_code(const char *s, size_t n, size_t *len)
{
    Ln *l;
    size_t nl = split(s, n, &l), i, a, b;
    SBuf o = SBUF_INIT;
    int block = 0;

    for (i = 0; i < nl && !fence(l[i].s, l[i].n); i++)
        ;
    if (i < nl) {
        block = 1;
        a = i + 1;
        for (b = a; b < nl && !fence(l[b].s, l[b].n); b++)
            ;
    } else {
        for (a = 0; a < nl && l[a].n == 0; a++)
            ;
        for (b = nl; b > a && l[b - 1].n == 0; b--)
            ;
    }
    for (i = a; i < b; i++) {
        sbuf_add(&o, l[i].s, l[i].n);
        if (block || i + 1 < b)
            sbuf_add(&o, "\n", 1);
    }
    /* trailing blanks of an answer with no block */
    while (!block && o.len > 0 && (o.p[o.len - 1] == ' ' || o.p[o.len - 1] == '\t' ||
                                   o.p[o.len - 1] == '\r'))
        o.len--;
    free(l);
    *len = o.len;
    sbuf_add(&o, "", 1);
    return sbuf_steal(&o);
}

static int same(const Ln *a, const Ln *b)
{
    return a->n == b->n && memcmp(a->s, b->s, a->n) == 0;
}

static void emit(SBuf *o, char c, const Ln *l)
{
    sbuf_add(o, &c, 1);
    sbuf_add(o, l->s, l->n);
    sbuf_add(o, "\n", 1);
}

void ai_diff(const char *a, size_t an, const char *b, size_t bn, SBuf *out)
{
    Ln *la, *lb;
    size_t na = split(a, an, &la), nb = split(b, bn, &lb), p = 0, q = 0, m, k, i, j;

    while (p < na && p < nb && same(&la[p], &lb[p]))
        p++;
    while (q < na - p && q < nb - p && same(&la[na - 1 - q], &lb[nb - 1 - q]))
        q++;
    for (i = 0; i < p; i++)
        emit(out, ' ', &la[i]);
    m = na - p - q;
    k = nb - p - q;
    if (m > 0 && k > 0 && m <= AI_DIFF_CELLS / (k + 1) / 2) {
        /* t[i][j]: the LCS of the lines of a from p+i and of b from p+j */
        size_t w = k + 1;
        unsigned *t = xmalloc((m + 1) * w * sizeof *t);

        for (i = m + 1; i-- > 0;)
            for (j = k + 1; j-- > 0;) {
                if (i == m || j == k)
                    t[i * w + j] = 0;
                else if (same(&la[p + i], &lb[p + j]))
                    t[i * w + j] = t[(i + 1) * w + j + 1] + 1;
                else
                    t[i * w + j] = t[(i + 1) * w + j] >= t[i * w + j + 1] ? t[(i + 1) * w + j]
                                                                        : t[i * w + j + 1];
            }
        for (i = 0, j = 0; i < m || j < k;) {
            if (i < m && j < k && same(&la[p + i], &lb[p + j])) {
                emit(out, ' ', &la[p + i]);
                i++;
                j++;
            } else if (j == k || (i < m && t[(i + 1) * w + j] >= t[i * w + j + 1])) {
                emit(out, '-', &la[p + i]);
                i++;
            } else {
                emit(out, '+', &lb[p + j]);
                j++;
            }
        }
        free(t);
    } else {
        for (i = 0; i < m; i++)
            emit(out, '-', &la[p + i]);
        for (j = 0; j < k; j++)
            emit(out, '+', &lb[p + j]);
    }
    for (i = na - q; i < na; i++)
        emit(out, ' ', &la[i]);
    free(la);
    free(lb);
}

int ai_block_at(const Buffer *b, size_t y, size_t *y0, size_t *y1)
{
    size_t i, open = 0;
    int in = 0;

    for (i = 0; i < b->nlines; i++) {
        const Line *l = &b->lines[i];

        if (!fence(l->s ? l->s : "", l->len))
            continue;
        if (!in) {
            if (i > y)
                return 0;
            open = i;
            in = 1;
        } else {
            in = 0;
            if (y >= open && y <= i) {
                *y0 = open + 1;
                *y1 = i;
                return 1;
            }
        }
    }
    if (in && y >= open) {
        *y0 = open + 1;
        *y1 = b->nlines;
        return 1;
    }
    return 0;
}
