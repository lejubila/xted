#include "complete.h"
#include "i18n.h"
#include "files.h"
#include "fuzzy.h"
#include "snippet.h"
#include "utf8.h"
#include "util.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAX_RAW 2048

typedef struct {
    char *w, *sig, *inc;
    int kind, score, std;
    size_t dist;            /* lines from the cursor; documents other than the current one: far */
} Raw;

typedef struct {
    Raw *v;
    size_t n;
    char **set;             /* every distinct word seen, to count each once */
    size_t setsize, setn;
    char prefix[256];
    size_t plen;
    int use_ctx;            /* after PHP's `use`: qualified names are the candidates */
    int types_only;         /* where a parameter's type goes: classes and type words only */
    int bonus;              /* added to the score of what is being reported (local variables) */
} Gather;

static int word_cp(const char *s, size_t len, size_t i, size_t *n)
{
    uint32_t cp;

    *n = (size_t)utf8_decode(s + i, len - i, &cp);
    return cp_is_word(cp);
}

size_t complete_prefix(const Buffer *b, size_t y, size_t x, size_t *start)
{
    const Line *l = &b->lines[y];
    size_t s = x, n;

    while (s > 0) {
        size_t p = utf8_prev(l->s, s);

        if (!word_cp(l->s, l->len, p, &n))
            break;
        s = p;
    }
    *start = s;
    return x - s;
}

/* True if w was not in the set; adds it. */
static int set_add(Gather *g, const char *w, size_t n)
{
    size_t h = 2166136261u, i;
    char *copy;

    for (i = 0; i < n; i++)
        h = (h ^ (unsigned char)w[i]) * 16777619u;
    h &= g->setsize - 1;
    while (g->set[h]) {
        if (strlen(g->set[h]) == n && memcmp(g->set[h], w, n) == 0)
            return 0;
        h = (h + 1) & (g->setsize - 1);
    }
    if (g->setn * 2 >= g->setsize)
        return 0;           /* full: ignore further words rather than grow without bound */
    copy = xmalloc(n + 1);
    memcpy(copy, w, n);
    copy[n] = '\0';
    g->set[h] = copy;
    g->setn++;
    return 1;
}

static int first_char_ok(const Gather *g, const char *w)
{
    char a = w[0], b = g->prefix[0];

    if (a >= 'A' && a <= 'Z')
        a = (char)(a + 32);
    if (b >= 'A' && b <= 'Z')
        b = (char)(b + 32);
    return a == b;
}

static void consider_sig(Gather *g, const char *w, size_t n, int kind, size_t dist,
                         const char *sig)
{
    char tmp[256];
    int score;

    if (g->types_only && kind != CAND_CLASS && kind != CAND_KEYWORD)
        return;
    if (n < g->plen || (n == g->plen && kind != CAND_SNIPPET && !(kind == CAND_CLASS && sig)) ||
        n >= sizeof tmp ||
        g->n >= MAX_RAW)
        return;
    memcpy(tmp, w, n);
    tmp[n] = '\0';
    if (g->plen > 0 && !first_char_ok(g, tmp))
        return;
    score = fuzzy_score(g->prefix, tmp);
    if (score < 0 || !set_add(g, w, n))
        return;
    /* the standard library is big: it must not bury the file's own names and the keywords */
    if (kind >= CAND_FUNC && dist >= 2)
        score -= 8;
    g->v[g->n].w = xstrdup(tmp);
    g->v[g->n].sig = sig && sig[0] ? xstrdup(sig) : NULL;
    g->v[g->n].kind = kind;
    g->v[g->n].score = score + g->bonus;
    g->v[g->n].dist = dist;
    g->v[g->n].std = 0;
    g->v[g->n].inc = NULL;
    g->n++;
}

static void consider(Gather *g, const char *w, size_t n, int kind, size_t dist)
{
    consider_sig(g, w, n, kind, dist, NULL);
}

/* A symbol from the index or the library: "name(params): type", the kind decides the letter. */
static void sym_cb(void *ctx, const char *name, int kind, const char *sig, const char *ret,
                   int rank)
{
    char buf[PM_PARAMS + PM_NAME + 96];
    int ck;
    size_t n, before;
    Gather *g = ctx;

    /* most of the library is rejected by the first letter: do not format it */
    if (g->plen > 0 && (strlen(name) < g->plen || !first_char_ok(g, name)))
        return;
    switch (kind) {
    case RULE_CLASS:
        ck = CAND_CLASS;
        break;
    case RULE_METHOD:
        ck = CAND_METHOD;
        break;
    case RULE_PROP:
    case RULE_VAR:
        ck = CAND_PROP;
        break;
    case RULE_CONST:
        ck = CAND_CONST;
        break;
    default:
        ck = CAND_FUNC;
        break;
    }
    n = (size_t)snprintf(buf, sizeof buf, "%s", name);
    if (ck == CAND_FUNC || ck == CAND_METHOD)
        n += (size_t)snprintf(buf + n, sizeof buf - n, "(%s)", sig);
    if (ck != CAND_CLASS && ret[0] && n < sizeof buf)
        snprintf(buf + n, sizeof buf - n, ": %s", ret);
    before = g->n;
    consider_sig(ctx, name, strlen(name), ck, (size_t)rank, ck == CAND_CLASS && rank < 2 ? NULL : buf);
    if (g->n > before)
        g->v[g->n - 1].std = rank >= 2;
}

/* A symbol of a header of the project that the file does not include: like the others, with the
 * include it needs (and a little lower than what the file already reaches). */
static void hdr_cb(void *ctx, const char *name, int kind, const char *sig, const char *ret,
                   const char *spec)
{
    Gather *g = ctx;
    size_t before = g->n, i, nl = strlen(name);

    sym_cb(ctx, name, kind, sig, ret, 3);
    if (!spec[0])
        return;                             /* reachable as it is: nothing to import */
    if (g->n > before) {
        g->v[g->n - 1].inc = xstrdup(spec);
        return;
    }
    /* the same name from a file the document already imports: give it the import too (a module
     * imported for another name) */
    for (i = 0; i < g->n; i++)
        if (!g->v[i].inc && !g->v[i].std && g->v[i].dist >= 1 && g->v[i].kind != CAND_LOCAL &&
            g->v[i].kind != CAND_KEYWORD && g->v[i].kind != CAND_SNIPPET &&
            strlen(g->v[i].w) == nl && memcmp(g->v[i].w, name, nl) == 0) {
            g->v[i].inc = xstrdup(spec);
            return;
        }
}

/* A class of the project for the suggestions: after `use` the qualified name itself, elsewhere
 * the short name with the qualified one as its signature (so accepting it can add the use). */
static void class_cb(void *ctx, const char *fq, int rank)
{
    Gather *g = ctx;

    if (g->use_ctx) {
        if (g->n < MAX_RAW && set_add(g, fq, strlen(fq))) {
            g->v[g->n].w = xstrdup(fq);
            g->v[g->n].sig = NULL;
            g->v[g->n].kind = CAND_CLASS;
            g->v[g->n].std = 0;
            g->v[g->n].inc = NULL;
            /* the closer the last segment is to what was typed, the better; the project first */
            {
                const char *last = strrchr(fq, '\\');
                size_t extra = strlen(last ? last + 1 : fq);

                g->v[g->n].score = 100 - rank * 20 - (int)(extra > 15 ? 15 : extra) +
                                   (strncmp(fq, "App\\", 4) == 0 ? 4 : 0);
            }
            g->v[g->n].dist = 1;
            g->n++;
        }
    } else {
        const char *last = strrchr(fq, '\\');

        last = last ? last + 1 : fq;
        /* the same class already found in a file the document includes (`new Foo` without its
         * use) carries no qualified name: give it this one, so that accepting it adds the use */
        {
            size_t i, ll = strlen(last);

            for (i = 0; i < g->n; i++)
                if (g->v[i].kind == CAND_CLASS && !g->v[i].sig && g->v[i].dist >= 1 &&
                    strlen(g->v[i].w) == ll && memcmp(g->v[i].w, last, ll) == 0) {
                    g->v[i].sig = xstrdup(fq);
                    return;
                }
        }
        consider_sig(g, last, strlen(last), CAND_CLASS, 2, fq);
    }
}

/* True if the word at start of line l is the name of an environment variable being read:
 * env('APP_|, os.getenv("|, process.env.|, ENV['|, a shell's $| or ${|. */
static int env_context(const Doc *cur, const Line *l, size_t start)
{
    /* the calls whose first argument (a string) is a variable's name */
    static const char *const calls[] = {
        "env(", "getenv(", "$_ENV[", "$_SERVER[", "Env::get(", "environ[", "environ.get(",
        "Getenv(", "LookupEnv(", "env::var(", "env::var_os(", "env!(", "option_env!(",
        "GetEnvironmentVariable(", "ENV[", "ENV.fetch(", "process.env[", "Deno.env.get(", NULL
    };
    static const char *const members[] = { "process.env.", "import.meta.env.", "Bun.env.", NULL };
    const char *lang = cur->syn ? syn_name(cur->syn) : "", *s = l->s;
    size_t k, j;
    char q;

    if (strcmp(lang, "Shell") == 0 || strcmp(lang, "Dotenv") == 0 || strcmp(lang, "Dockerfile") == 0)
        return (start > 0 && s[start - 1] == '$') ||
               (start > 1 && s[start - 1] == '{' && s[start - 2] == '$');
    for (k = 0; members[k]; k++) {
        size_t ml = strlen(members[k]);

        if (start >= ml && memcmp(s + start - ml, members[k], ml) == 0 &&
            (start == ml || !(isalnum((unsigned char)s[start - ml - 1]) || s[start - ml - 1] == '_')))
            return 1;
    }
    if (start == 0)
        return 0;
    q = s[start - 1];
    if (q != '\'' && q != '"' && q != '`')
        return 0;
    for (j = start - 1; j > 0 && s[j - 1] == ' '; j--)
        ;
    for (k = 0; calls[k]; k++) {
        size_t cl = strlen(calls[k]);

        if (j >= cl && memcmp(s + j - cl, calls[k], cl) == 0 &&
            (j == cl || !isalnum((unsigned char)calls[k][0]) ||
             !(isalnum((unsigned char)s[j - cl - 1]) || s[j - cl - 1] == '_')))
            return 1;
    }
    return 0;
}

static void env_cb(void *ctx, const char *name, const char *file)
{
    char sig[200];

    /* the popup shows the signature in place of the name: the name and where it comes from */
    snprintf(sig, sizeof sig, "%.120s  %.60s", name, file);
    consider_sig(ctx, name, strlen(name), CAND_CONST, 0, sig);
}

/* True if the word at [start, x) of a PHP line follows `use` (maybe qualified: use A\B\C);
 * *qs is where the qualified name begins. */
static int use_context(const Buffer *b, size_t y, size_t start, size_t *qs)
{
    const Line *l = &b->lines[y];
    size_t s = start, k;

    while (s > 0 && (l->s[s - 1] == '\\' || (l->s[s - 1] & 0x80) || isalnum((unsigned char)l->s[s - 1]) ||
                     l->s[s - 1] == '_'))
        s--;
    k = s;
    while (k > 0 && l->s[k - 1] == ' ')
        k--;
    if (k == s || k < 3 || memcmp(l->s + k - 3, "use", 3) != 0)
        return 0;
    for (s = 0; s < k - 3; s++)
        if (l->s[s] != ' ' && l->s[s] != '\t')
            return 0;
    *qs = start;
    while (*qs > 0 && (l->s[*qs - 1] == '\\' || isalnum((unsigned char)l->s[*qs - 1]) ||
                       l->s[*qs - 1] == '_'))
        (*qs)--;
    return 1;
}

static void scan_line(Gather *g, const Line *l, size_t dist, int is_cursor_line, size_t skip_x)
{
    size_t i = 0;

    while (i < l->len) {
        size_t n, start;

        if (!word_cp(l->s, l->len, i, &n)) {
            i += n;
            continue;
        }
        start = i;
        while (i < l->len && word_cp(l->s, l->len, i, &n))
            i += n;
        /* the word being typed is not a suggestion for itself */
        if (is_cursor_line && start == skip_x)
            continue;
        consider(g, l->s + start, i - start, CAND_WORD, dist);
    }
}

static void kw_cb(const char *w, size_t n, int cls, void *ctx)
{
    const Gather *g = ctx;

    if (g->types_only && cls != SC_TYPE)
        return;
    consider(ctx, w, n, CAND_KEYWORD, 0);
}

/* A parameter or a variable of the function around the cursor */
static void local_cb(void *ctx, const char *name, int kind, const char *sig, const char *ret,
                     int rank)
{
    (void)kind;
    (void)sig;
    (void)ret;
    (void)rank;
    consider(ctx, name, strlen(name), CAND_LOCAL, 0);
}

static int raw_cmp(const void *pa, const void *pb)
{
    const Raw *a = pa, *b = pb;

    if (a->score != b->score)
        return b->score - a->score;
    if (a->dist != b->dist)
        return a->dist < b->dist ? -1 : 1;
    return strcmp(a->w, b->w);
}

void complete_close(Complete *c)
{
    size_t i;

    for (i = 0; i < c->n; i++) {
        free(c->v[i].text);
        free(c->v[i].sig);
        free(c->v[i].inc);
    }
    c->n = 0;
    c->on = 0;
    c->picked = 0;
    c->choice = 0;
    c->sel = c->top = 0;
    c->rows = 0;
    c->scanning = 0;
}

void complete_choices(Complete *c, const char *items, size_t y, size_t x)
{
    complete_close(c);
    while (*items) {
        size_t n = strcspn(items, "\x1f");
        Cand *v;

        if (c->n == c->cap) {
            c->cap = c->cap ? c->cap * 2 : 16;
            c->v = xrealloc(c->v, c->cap * sizeof *c->v);
        }
        v = &c->v[c->n++];
        memset(v, 0, sizeof *v);
        v->text = xmalloc(n + 1);
        memcpy(v->text, items, n);
        v->text[n] = '\0';
        items += n + (items[n] != '\0');
    }
    c->on = c->n > 0;
    c->choice = 1;
    c->y = y;
    c->x = x;
}

void complete_free(Complete *c)
{
    complete_close(c);
    free(c->v);
    sym_cache_free(c->sc);
    memset(c, 0, sizeof *c);
}

/* ---- Markdown ---------------------------------------------------------- */

enum { MDC_NONE, MDC_LINE, MDC_FENCE, MDC_FILE, MDC_ANCHOR };

static int md_doc(const Doc *d)
{
    return d->syn && strcmp(syn_name(d->syn), "Markdown") == 0;
}

/* What is completed at x in a Markdown line, and where it starts: in a link after "](" a file
 * of the folder or (after #) a heading of the document; after ``` a language; at the start of
 * the line (after its indentation) what a line of Markdown starts with. */
static int md_context(const Line *l, size_t x, size_t *start)
{
    size_t i, ind = 0;

    for (i = x; i > 0; i--) {
        char c = l->s[i - 1];

        if (c == ' ' || c == '\t' || c == ')')
            break;
        if (c == '(' && i >= 2 && l->s[i - 2] == ']') {
            *start = i;
            return i < x && l->s[i] == '#' ? MDC_ANCHOR : MDC_FILE;
        }
    }
    while (ind < l->len && (l->s[ind] == ' ' || l->s[ind] == '\t'))
        ind++;
    if (x <= ind)
        return MDC_NONE;
    if (x >= ind + 3 && memcmp(l->s + ind, "```", 3) == 0) {
        for (i = ind + 3; i < x; i++)
            if (!isalnum((unsigned char)l->s[i]) && !strchr("+-_#.", l->s[i]))
                return MDC_NONE;
        *start = ind + 3;
        return MDC_FENCE;
    }
    if (!strchr("#-*+>`|[!123456789", l->s[ind]))
        return MDC_NONE;
    /* a space only in "- [ ]" */
    for (i = ind; i < x; i++)
        if (l->s[i] == ' ' && !(x - ind >= 2 && l->s[ind] == '-' && l->s[ind + 1] == ' ' && i <= ind + 3))
            return MDC_NONE;
    *start = ind;
    return MDC_LINE;
}

/* What each start of a line is, shown with it in the popup. */
static const struct {
    const char *name, *what;
} md_starts[] = {
    { "#", N_("Heading 1") }, { "##", N_("Heading 2") }, { "###", N_("Heading 3") },
    { "####", N_("Heading 4") }, { "#####", N_("Heading 5") }, { "######", N_("Heading 6") },
    { "-", N_("Bulleted list") }, { "- [ ]", N_("Task") }, { "*", N_("Bulleted list") },
    { "1.", N_("Numbered list") }, { ">", N_("Quote") }, { "```", N_("Code block") },
    { "|", N_("Table") }, { "---", N_("Horizontal rule") }, { "[", N_("Link") }, { "![", N_("Image") },
};

/* The languages of a fenced block. */
static const char *const md_langs[] = {
    "bash", "bat", "c", "cpp", "csharp", "css", "diff", "go", "html", "ini", "java", "javascript", "json",
    "kotlin", "lua", "makefile", "markdown", "perl", "php", "powershell", "python", "ruby", "rust", "sh", "sql",
    "swift", "text", "toml", "typescript", "xml", "yaml",
};

static void md_file_cb(const char *rel, void *ctx)
{
    consider(ctx, rel, strlen(rel), CAND_WORD, 0);
}

/* The anchor of a heading, as GitHub makes it: lower case, spaces as -, no punctuation. */
static void md_anchor(Gather *g, const char *s, size_t n)
{
    char a[200];
    size_t i, k = 0;

    a[k++] = '#';
    for (i = 0; i < n && k + 1 < sizeof a; i++) {
        unsigned char c = (unsigned char)s[i];

        if (c == ' ')
            a[k++] = '-';
        else if (isalnum(c) || c >= 0x80 || c == '-' || c == '_')
            a[k++] = (char)tolower(c);
    }
    if (k > 1)
        consider(g, a, k, CAND_WORD, 0);
}

static void md_gather(Gather *g, const Doc *cur, int what)
{
    size_t i;

    if (what == MDC_LINE) {
        for (i = 0; i < sizeof md_starts / sizeof md_starts[0]; i++) {
            char shown[96];

            /* the popup shows this: what goes in the text, and what it is */
            snprintf(shown, sizeof shown, "%-6s %s", md_starts[i].name, tr(md_starts[i].what));
            consider_sig(g, md_starts[i].name, strlen(md_starts[i].name), CAND_SNIPPET, 0, shown);
        }
    } else if (what == MDC_FENCE) {
        for (i = 0; i < sizeof md_langs / sizeof md_langs[0]; i++)
            consider(g, md_langs[i], strlen(md_langs[i]), CAND_KEYWORD, 0);
    } else if (what == MDC_ANCHOR) {
        for (i = 0; i < cur->buf.nlines; i++) {
            const Line *l = &cur->buf.lines[i];
            size_t h = 0;

            while (h < l->len && h < 6 && l->s[h] == '#')
                h++;
            if (h > 0 && h < l->len && l->s[h] == ' ')
                md_anchor(g, l->s + h + 1, l->len - h - 1);
        }
    } else {
        /* the files under the folder of the document, as a link to them is written */
        char *dir = cur->buf.path ? xstrdup(cur->buf.path) : xstrdup(".");
        char *slash = strrchr(dir, '/');

        if (cur->buf.path && slash)
            *(slash == dir ? slash + 1 : slash) = '\0';
        else if (cur->buf.path) {
            free(dir);
            dir = xstrdup(".");
        }
        files_scan(dir, md_file_cb, g);
        free(dir);
    }
}

enum { SNC_NONE, SNC_SKIP, SNC_HEAD, SNC_BODY, SNC_VAR, SNC_DISABLE };

static int sn_doc(const Doc *d)
{
    return d->syn && strcmp(syn_name(d->syn), "Snippets") == 0;
}

/* Line l starts with keyword w (followed by nothing or a blank). */
static int sn_kw(const Line *l, const char *w)
{
    size_t n = strlen(w);

    return l->len >= n && memcmp(l->s, w, n) == 0 &&
           (l->len == n || l->s[n] == ' ' || l->s[n] == '\t');
}

/* What is completed at start (where the word typed starts) of line y of a .snippets file: the
 * keywords at the start of a line, a variable after $ or ${, a built-in name after "disable",
 * the words of the language in a body; SNC_SKIP elsewhere (a name, a description). */
static int sn_context(const Buffer *b, size_t y, size_t start)
{
    const Line *l = &b->lines[y];
    size_t i = y, d;
    int body = 0;

    while (i-- > 0)
        if (sn_kw(&b->lines[i], "endsnippet") || sn_kw(&b->lines[i], "snippet")) {
            body = sn_kw(&b->lines[i], "snippet");
            break;
        }
    if (!body)
        return start == 0 ? SNC_HEAD : sn_kw(l, "disable") ? SNC_DISABLE : SNC_SKIP;
    /* an odd run of $ before the name (or before its {): $$ is a dollar */
    d = start > 0 && l->s[start - 1] == '{' ? start - 1 : start;
    for (i = d; i > 0 && l->s[i - 1] == '$'; i--)
        ;
    return (d - i) % 2 ? SNC_VAR : SNC_BODY;
}

/* The language of a .snippets file, from its name (none for all.snippets); syn_free it. */
static Syntax *sn_target(const Doc *d)
{
    const char *p = d->buf.path, *base;
    char name[64];
    size_t l = p ? strlen(p) : 0;

    if (l < 9 || strcmp(p + l - 9, ".snippets") != 0)
        return NULL;
    base = strrchr(p, '/');
    base = base ? base + 1 : p;
    snprintf(name, sizeof name, "%.*s", (int)(p + l - 9 - base), base);
    return strcmp(name, "all") == 0 ? NULL : syn_by_name(name);
}

/* A candidate with what it is beside it in the popup. */
static void sn_shown(Gather *g, const char *name, const char *what)
{
    char shown[96];

    snprintf(shown, sizeof shown, "%-11s %s", name, what);
    consider_sig(g, name, strlen(name), CAND_SNIPPET, 0, shown);
}

static void sn_gather(Gather *g, const Doc *cur, int what, size_t start, size_t *budget)
{
    Syntax *t = sn_target(cur);
    size_t i, n;

    if (what == SNC_HEAD) {
        sn_shown(g, "snippet", tr("Start of a snippet"));
        sn_shown(g, "disable", tr("Hides a built-in snippet"));
        *budget = 0;
    } else if (what == SNC_VAR) {
        const SnipVarDef *v = snip_vars(&n);

        for (i = 0; i < n; i++) {
            char shown[128];

            snprintf(shown, sizeof shown, "%-20s %s", v[i].name, tr(v[i].what));
            consider_sig(g, v[i].name, strlen(v[i].name), CAND_SNIPPET, 0, shown);
        }
        *budget = 0;
    } else if (what == SNC_DISABLE) {
        const SnipDef *s = snip_lang(t ? syn_name(t) : NULL, &n);

        for (i = 0; i < n; i++)
            consider(g, s[i].name, strlen(s[i].name), CAND_WORD, 0);
        *budget = 0;
    } else {
        if (start == 0)
            sn_shown(g, "endsnippet", tr("End of a snippet"));
        syn_each_word(t, kw_cb, g);
    }
    syn_free(t);
}

int complete_open(Complete *c, Doc *const *docs, size_t ndocs, Doc *cur, size_t y, size_t x)
{
    Gather g;
    const Buffer *b = &cur->buf;
    size_t start, plen, i, budget = COMPLETE_SCAN_LINES, d, take, sep = (size_t)-1, qs = 0;
    int php = cur->syn && strncmp(syn_name(cur->syn), "PHP", 3) == 0, use_ctx = 0, env_ctx = 0;
    int mdc = MDC_NONE, snc = SNC_NONE;
    size_t mstart = 0;

    complete_close(c);
    plen = complete_prefix(b, y, x, &start);
    if (md_doc(cur) && (mdc = md_context(&b->lines[y], x, &mstart)) != MDC_NONE) {
        start = mstart;                 /* from the first character (or none, in a link) */
        plen = x - mstart;
    } else if (sn_doc(cur) && (snc = sn_context(b, y, start)) != SNC_BODY) {
        if (snc == SNC_SKIP)
            return 0;
    } else if (env_context(cur, &b->lines[y], start)) {
        env_ctx = 1;                    /* only the .env variables make sense, from no letter on */
    } else if (php && use_context(b, y, start, &qs)) {
        use_ctx = 1;
        start = qs;
        plen = x - qs;
    } else if (syn_rule_count(cur->syn) > 0) {
        sep = sym_member_at(cur->syn, b, y, start);
    }
    if (plen >= sizeof g.prefix ||
        (!use_ctx && !env_ctx && !mdc && snc != SNC_VAR && snc != SNC_DISABLE &&
         sep == (size_t)-1 && plen < (c->min_prefix ? c->min_prefix : COMPLETE_MIN_PREFIX)))
        return 0;
    memset(&g, 0, sizeof g);
    g.use_ctx = use_ctx;
    memcpy(g.prefix, b->lines[y].s + start, plen);
    g.prefix[plen] = '\0';
    g.plen = plen;
    g.v = xmalloc(MAX_RAW * sizeof *g.v);
    g.setsize = 8192;
    g.set = xmalloc(g.setsize * sizeof *g.set);
    memset(g.set, 0, g.setsize * sizeof *g.set);

    if (snc) {
        sn_gather(&g, cur, snc, start, &budget);
    } else if (mdc) {
        md_gather(&g, cur, mdc);
        budget = 0;                     /* the words of the text would only be in the way */
    } else if (env_ctx) {
        if (!c->sc)
            c->sc = sym_cache_new();
        sym_env_keys(c->sc, cur, env_cb, &g);
        budget = 0;
    } else if (use_ctx) {
        if (!c->sc)
            c->sc = sym_cache_new();
        sym_budget(c->sc, COMPLETE_SCAN_MS);
        sym_classes(c->sc, cur, g.prefix, plen, 1, class_cb, &g);
        budget = 0;
    } else if (sep != (size_t)-1) {
        if (!c->sc)
            c->sc = sym_cache_new();
        sym_budget(c->sc, COMPLETE_SCAN_MS);
        sym_members(c->sc, docs, ndocs, cur, y, sep, sym_cb, &g);
        budget = 0;                 /* after an operator only members make sense */
    } else {
        size_t ns, k;
        const Snip *sd = snip_for(cur->syn ? syn_name(cur->syn) : NULL, cur->buf.path, &ns);
        SymCall call;
        int in_call = 0;

        if (syn_rule_count(cur->syn) > 0 && sym_call_at(cur->syn, b, y, start, &call)) {
            in_call = 1;
            /* the type of a parameter in a definition: nothing else makes sense there */
            if (call.decl && call.typepos) {
                g.types_only = 1;
                budget = 0;
            }
        }
        /* snippets first: a snippet named like a keyword wins */
        for (k = 0; k < ns && !g.types_only; k++) {
            char shown[96];

            /* the popup shows its description too (cut where a character starts) */
            if (sd[k].desc) {
                size_t l = (size_t)snprintf(shown, sizeof shown, "%s  %s", sd[k].name, sd[k].desc);

                if (l >= sizeof shown)
                    l = sizeof shown - 1;
                if (l > 64)
                    l = 64;
                while (l > 0 && ((unsigned char)shown[l] & 0xC0) == 0x80)
                    l--;
                shown[l] = '\0';
            }
            consider_sig(&g, sd[k].name, strlen(sd[k].name), CAND_SNIPPET, 0,
                         sd[k].desc ? shown : NULL);
        }
        if (syn_rule_count(cur->syn) > 0) {
            if (!c->sc)
                c->sc = sym_cache_new();
            sym_budget(c->sc, COMPLETE_SCAN_MS);
            /* PHP variables are written with a $ the user has typed: names come without it */
            if (!g.types_only && !(php && (start == 0 || b->lines[y].s[start - 1] != '$'))) {
                g.bonus = in_call ? 10 : 6;
                sym_locals(c->sc, cur, y, start, local_cb, &g);
                g.bonus = 0;
            }
            sym_globals(c->sc, docs, ndocs, cur, sym_cb, &g);
            if (plen >= 2)
                sym_project_symbols(c->sc, docs, ndocs, cur, hdr_cb, &g);
            if (php && plen >= 3 && (start == 0 || b->lines[y].s[start - 1] != '$'))
                sym_classes(c->sc, cur, g.prefix, plen, 0, class_cb, &g);
        }
        /* after the symbols: a library class called like a keyword (Exception) keeps its use */
        syn_each_word(cur->syn, kw_cb, &g);
    }
    /* the current document outward from the cursor line */
    for (d = 0; budget > 0; d++) {
        int more = 0;

        if (d <= y) {
            scan_line(&g, &b->lines[y - d], d, d == 0, start);
            budget--;
            more = 1;
        }
        if (d > 0 && y + d < b->nlines && budget > 0) {
            scan_line(&g, &b->lines[y + d], d, 0, 0);
            budget--;
            more = 1;
        }
        if (!more)
            break;
    }
    for (i = 0; i < ndocs && budget > 0; i++) {
        size_t k;

        if (docs[i] == cur)
            continue;
        for (k = 0; k < docs[i]->buf.nlines && budget > 0; k++, budget--)
            scan_line(&g, &docs[i]->buf.lines[k], (size_t)1 << 30, 0, 0);
    }

    qsort(g.v, g.n, sizeof *g.v, raw_cmp);
    take = g.n;
    if (take > 64)
        take = 64;
    for (i = 0; i < take; i++) {
        if (c->n == c->cap) {
            c->cap = c->cap ? c->cap * 2 : 16;
            c->v = xrealloc(c->v, c->cap * sizeof *c->v);
        }
        c->v[c->n].text = g.v[i].w;
        c->v[c->n].sig = g.v[i].sig;
        c->v[c->n].kind = g.v[i].kind;
        c->v[c->n].std = g.v[i].std;
        c->v[c->n].inc = g.v[i].inc;
        c->n++;
    }
    for (i = take; i < g.n; i++) {
        free(g.v[i].w);
        free(g.v[i].inc);
        free(g.v[i].sig);
    }
    for (i = 0; i < g.setsize; i++)
        free(g.set[i]);
    free(g.set);
    free(g.v);
    c->y = y;
    c->x = start;
    c->on = c->n > 0;
    c->scanning = c->sc && sym_busy(c->sc);
    c->scan_doc = cur;
    c->scan_y = y;
    c->scan_x = x;
    c->scan_gen = cur->buf.gen;
    return c->on;
}

int complete_resume(Complete *c, Doc *const *docs, size_t ndocs, Doc *cur, size_t y, size_t x)
{
    char *keep = NULL;
    size_t top = c->top, picked = c->picked, i;
    unsigned spin = c->spin + 1;

    if (!c->scanning || c->scan_doc != cur || c->scan_y != y || c->scan_x != x ||
        c->scan_gen != cur->buf.gen) {
        c->scanning = 0;
        return 0;
    }
    if (c->on && c->sel < c->n)
        keep = xstrdup(c->v[c->sel].text);
    complete_open(c, docs, ndocs, cur, y, x);
    c->spin = spin;
    if (keep) {
        for (i = 0; i < c->n; i++)
            if (strcmp(c->v[i].text, keep) == 0) {
                c->sel = i;
                c->top = top <= i ? top : i;
                c->picked = (int)picked;
                break;
            }
        free(keep);
    }
    return 1;
}

static int param_optional(const char *p, size_t n)
{
    size_t i;
    int d = 0;

    if (n > 0 && p[0] == '[')
        return 1;
    if (n > 0 && p[0] == '*')
        return 1;
    for (i = 0; i < n; i++) {
        if (p[i] == '(' || p[i] == '[' || p[i] == '{' || p[i] == '<')
            d++;
        else if ((p[i] == ')' || p[i] == ']' || p[i] == '}' || p[i] == '>') && d > 0)
            d--;
        else if (d == 0 && p[i] == '=')
            return 1;
        else if (d == 0 && p[i] == '?' && i + 1 < n && p[i + 1] == ':')
            return 1;
        else if (p[i] == '.' && i + 2 < n && p[i + 1] == '.' && p[i + 2] == '.')
            return 1;
    }
    return 0;
}

static void body_add(SBuf *b, const char *s, size_t n)
{
    size_t i;

    for (i = 0; i < n; i++) {
        if (s[i] == '$')
            sbuf_adds(b, "$$");
        else if (s[i] != '}')
            sbuf_add(b, s + i, 1);
    }
}

int complete_call_body(const Cand *c, SBuf *body)
{
    const char *sg = c->sig, *p, *q, *start;
    size_t nparams = 0, nstops = 0, name_len;
    int depth = 0, any = 0;
    SBuf out = SBUF_INIT;

    if ((c->kind != CAND_FUNC && c->kind != CAND_METHOD) || !sg)
        return 0;
    name_len = strlen(c->text);
    if (strncmp(sg, c->text, name_len) != 0 || sg[name_len] != '(')
        return 0;
    start = sg + name_len + 1;
    for (q = start; *q; q++) {
        if (*q == '(' || *q == '[' || *q == '{')
            depth++;
        else if ((*q == ')' || *q == ']' || *q == '}') && depth-- == 0)
            break;
    }
    if (*q != ')')
        return 0;
    /* [start, q) are the parameters */
    for (p = start; p < q && (*p == ' ' || *p == '\t'); p++)
        ;
    if (p == q) {
        /* no parameters: a plain call, no placeholders */
        body_add(body, c->text, name_len);
        sbuf_adds(body, "()");
        return 2;
    }
    body_add(&out, c->text, name_len);
    sbuf_adds(&out, "(");
    depth = 0;
    for (p = start; p <= q; p++) {
        if (p < q && (*p == '(' || *p == '[' || *p == '{' || *p == '<'))
            depth++;
        else if (p < q && (*p == ')' || *p == ']' || *p == '}' || (*p == '>' && p[-1] != '-')) &&
                 depth > 0)
            depth--;
        if (p == q || (*p == ',' && depth == 0)) {
            const char *a = start, *z = p;

            while (a < z && (*a == ' ' || *a == '\t'))
                a++;
            while (z > a && (z[-1] == ' ' || z[-1] == '\t'))
                z--;
            if (z > a) {
                nparams++;
                if (!param_optional(a, (size_t)(z - a))) {
                    if (any)
                        sbuf_adds(&out, ", ");
                    if (nstops < 8) {
                        sbuf_addf(&out, "${%zu:", ++nstops);
                        body_add(&out, a, (size_t)(z - a));
                        sbuf_adds(&out, "}");
                    } else {
                        body_add(&out, a, (size_t)(z - a));
                    }
                    any = 1;
                }
            }
            start = p + 1;
        }
    }
    if (!any)
        sbuf_adds(&out, nparams ? "$1" : "");
    sbuf_adds(&out, ")$0");
    sbuf_add(body, out.p, out.len);
    sbuf_free(&out);
    return 1;
}

void complete_move(Complete *c, long delta)
{
    long s;

    if (c->n == 0)
        return;
    s = (long)c->sel + delta;
    if (s < 0)
        s = (long)c->n - 1;
    if (s >= (long)c->n)
        s = 0;
    c->sel = (size_t)s;
    c->picked = 1;
    {
        size_t rows = c->rows ? c->rows : COMPLETE_ROWS;

        if (c->sel < c->top)
            c->top = c->sel;
        if (c->sel >= c->top + rows)
            c->top = c->sel - rows + 1;
    }
}
