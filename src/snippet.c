#include "snippet.h"
#include "cfgsave.h"
#include "i18n.h"
#include "json.h"
#include "sys.h"

#include <ctype.h>
#include <dirent.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>

static const SnipDef snips_c[] = {
    { "for", "for (${1:int i = 0}; ${2:i < n}; ${3:i++}) {\n\t$0\n}" },
    { "while", "while (${1:cond}) {\n\t$0\n}" },
    { "do", "do {\n\t$0\n} while (${1:cond});" },
    { "if", "if (${1:cond}) {\n\t$0\n}" },
    { "ife", "if (${1:cond}) {\n\t$2\n} else {\n\t$0\n}" },
    { "switch", "switch (${1:expr}) {\ncase ${2:x}:\n\t$0\n\tbreak;\ndefault:\n\tbreak;\n}" },
    { "func", "${1:void} ${2:name}(${3:void})\n{\n\t$0\n}" },
    { "main", "int main(int argc, char **argv)\n{\n\t$0\n\treturn 0;\n}" },
    { "struct", "typedef struct {\n\t$0\n} ${1:Name};" },
    { "inc", "#include <${1:stdio.h}>" },
    { "guard", "#ifndef ${1:NAME_H}\n#define $1\n\n$0\n\n#endif" },
};

static const SnipDef snips_py[] = {
    { "for", "for ${1:item} in ${2:items}:\n\t${0:pass}" },
    { "while", "while ${1:cond}:\n\t${0:pass}" },
    { "if", "if ${1:cond}:\n\t${0:pass}" },
    { "ife", "if ${1:cond}:\n\t${2:pass}\nelse:\n\t${0:pass}" },
    { "def", "def ${1:name}(${2:args}):\n\t${0:pass}" },
    { "class", "class ${1:Name}:\n\tdef __init__(self${2:}):\n\t\t${0:pass}" },
    { "main", "if __name__ == \"__main__\":\n\t${0:main()}" },
    { "try", "try:\n\t${1:pass}\nexcept ${2:Exception} as ${3:e}:\n\t${0:raise}" },
    { "with", "with ${1:open(path)} as ${2:f}:\n\t${0:pass}" },
};

static const SnipDef snips_js[] = {
    { "for", "for (let ${1:i} = 0; $1 < ${2:n}; $1++) {\n\t$0\n}" },
    { "forof", "for (const ${1:item} of ${2:items}) {\n\t$0\n}" },
    { "while", "while (${1:cond}) {\n\t$0\n}" },
    { "if", "if (${1:cond}) {\n\t$0\n}" },
    { "ife", "if (${1:cond}) {\n\t$2\n} else {\n\t$0\n}" },
    { "function", "function ${1:name}(${2:args}) {\n\t$0\n}" },
    { "arrow", "const ${1:name} = (${2:args}) => {\n\t$0\n};" },
    { "class", "class ${1:Name} {\n\tconstructor(${2:args}) {\n\t\t$0\n\t}\n}" },
    { "try", "try {\n\t$1\n} catch (${2:e}) {\n\t$0\n}" },
    { "log", "console.log(${1:value});$0" },
};

static const SnipDef snips_php[] = {
    { "for", "for ($i = 0; $i < ${1:$n}; $i++) {\n\t$0\n}" },
    { "foreach", "foreach ($$${1:items} as $$${2:item}) {\n\t$0\n}" },
    { "if", "if (${1:cond}) {\n\t$0\n}" },
    { "ife", "if (${1:cond}) {\n\t$2\n} else {\n\t$0\n}" },
    { "function", "function ${1:name}(${2:$args}) {\n\t$0\n}" },
    { "class", "class ${1:Name}\n{\n\tpublic function __construct(${2:})\n\t{\n\t\t$0\n\t}\n}" },
    { "try", "try {\n\t$1\n} catch (${2:Exception} $$${3:e}) {\n\t$0\n}" },
    { "echo", "echo ${1:$value};$0" },
    { "php", "<?php\n\n$0" },
};

static const SnipDef snips_sh[] = {
    { "for", "for ${1:i} in ${2:list}; do\n\t$0\ndone" },
    { "while", "while ${1:cond}; do\n\t$0\ndone" },
    { "if", "if ${1:cond}; then\n\t$0\nfi" },
    { "ife", "if ${1:cond}; then\n\t$2\nelse\n\t$0\nfi" },
    { "case", "case ${1:\"$var\"} in\n\t${2:pattern})\n\t\t$0\n\t\t;;\nesac" },
    { "func", "${1:name}() {\n\t$0\n}" },
};

#define N(a) (sizeof a / sizeof a[0])

/* Markdown: what a line starts with (the popup offers them from the first character typed). */
static const SnipDef snips_md[] = {
    { "#", "# $0" },
    { "##", "## $0" },
    { "###", "### $0" },
    { "####", "#### $0" },
    { "#####", "##### $0" },
    { "######", "###### $0" },
    { "-", "- $0" },
    { "- [ ]", "- [ ] $0" },
    { "*", "* $0" },
    { "1.", "1. $0" },
    { ">", "> $0" },
    { "```", "```$1\n$0\n```" },
    { "|", "| ${1:A} | ${2:B} |\n| --- | --- |\n| $3 | $4 |\n$0" },
    { "---", "---\n$0" },
    { "[", "[${1:text}](${2:url})$0" },
    { "![", "![${1:text}](${2:image})$0" },
};

/* For the .snippets files themselves. */
static const SnipDef snips_snip[] = {
    { "snippet", "# ${1:description}\nsnippet ${2:name}\n$0\nendsnippet" },
};

static const SnipVarDef vars[] = {
    { "TM_FILENAME", N_("the name of the file") },
    { "TM_FILENAME_BASE", N_("the name of the file without its extension") },
    { "TM_DIRECTORY", N_("the folder of the file") },
    { "TM_FILEPATH", N_("the full path of the file") },
    { "TM_SELECTED_TEXT", N_("the text that was selected") },
    { "SELECTION", N_("the text that was selected") },
    { "CLIPBOARD", N_("the last text copied") },
    { "TM_LINE_NUMBER", N_("the number of the line, from 1") },
    { "TM_LINE_INDEX", N_("the number of the line, from 0") },
    { "CURRENT_YEAR", N_("the year (2026)") },
    { "CURRENT_YEAR_SHORT", N_("the year, two digits (26)") },
    { "CURRENT_MONTH", N_("the month (01-12)") },
    { "CURRENT_DATE", N_("the day of the month (01-31)") },
    { "CURRENT_HOUR", N_("the hour (00-23)") },
    { "CURRENT_MINUTE", N_("the minute (00-59)") },
    { "CURRENT_SECOND", N_("the second (00-59)") },
    { "CURRENT_SECONDS_UNIX", N_("the seconds since 1970") },
    { "RANDOM", N_("six random digits") },
};

const SnipVarDef *snip_vars(size_t *n)
{
    *n = N(vars);
    return vars;
}

const SnipDef *snip_lang(const char *lang, size_t *n)
{
    *n = 0;
    if (!lang)
        return NULL;
    if (strcmp(lang, "C") == 0) {
        *n = N(snips_c);
        return snips_c;
    }
    if (strcmp(lang, "Python") == 0) {
        *n = N(snips_py);
        return snips_py;
    }
    if (strcmp(lang, "PHP") == 0 || strcmp(lang, "PHP/HTML") == 0) {
        *n = N(snips_php);
        return snips_php;
    }
    if (strcmp(lang, "JavaScript") == 0 || strcmp(lang, "TypeScript") == 0) {
        *n = N(snips_js);
        return snips_js;
    }
    if (strcmp(lang, "Shell") == 0) {
        *n = N(snips_sh);
        return snips_sh;
    }
    if (strcmp(lang, "Markdown") == 0) {
        *n = N(snips_md);
        return snips_md;
    }
    if (strcmp(lang, "Snippets") == 0) {
        *n = N(snips_snip);
        return snips_snip;
    }
    return NULL;
}


/* ---- bodies ------------------------------------------------------------- */

#define SNIP_NUMS 100           /* $0 .. $99 */
#define SNIP_OCC 64             /* the placeholders of a body that are looked at */

/* The body is read twice: the first time for the default of each number (wherever it is
 * written), the second time to write the text, every place of a number with that default. */
typedef struct {
    int vsc, pass;
    const SnipVars *vars;
    char *def[SNIP_NUMS];
    struct { int num; size_t off, len; } occ[SNIP_OCC];
    size_t nocc, base;
    char ch[SNIP_CHOICES];      /* the items of the choices, as in SnipStops */
    size_t chlen, choff[SNIP_NUMS];
} Ps;

static size_t seq(Ps *p, const char *s, size_t i, int depth, SBuf *o);

static int var_start(char c)
{
    return (c >= 'A' && c <= 'Z') || c == '_';
}

static int var_char(char c)
{
    return var_start(c) || (c >= '0' && c <= '9');
}

/* The value of the variable name[0, n) (buf may hold it); NULL if it is not a variable. */
static const char *var_value(const SnipVars *v, const char *name, size_t n, char *buf, size_t bn)
{
    static const char *const timefmt[][2] = {
        { "CURRENT_YEAR", "%Y" }, { "CURRENT_YEAR_SHORT", "%y" }, { "CURRENT_MONTH", "%m" },
        { "CURRENT_DATE", "%d" }, { "CURRENT_HOUR", "%H" }, { "CURRENT_MINUTE", "%M" },
        { "CURRENT_SECOND", "%S" },
    };
    const char *path = v ? v->path : NULL, *slash = path ? strrchr(path, '/') : NULL;
    const char *file = path ? (slash ? slash + 1 : path) : "";
    char nm[32];
    size_t k;

    if (n >= sizeof nm)
        return NULL;
    memcpy(nm, name, n);
    nm[n] = '\0';
    buf[0] = '\0';
    for (k = 0; k < sizeof timefmt / sizeof timefmt[0]; k++)
        if (strcmp(nm, timefmt[k][0]) == 0) {
            time_t t = time(NULL);
            struct tm *tm = localtime(&t);

            if (!tm || !strftime(buf, bn, timefmt[k][1], tm))
                buf[0] = '\0';
            return buf;
        }
    if (strcmp(nm, "CURRENT_SECONDS_UNIX") == 0) {
        snprintf(buf, bn, "%lld", (long long)time(NULL));
        return buf;
    }
    if (strcmp(nm, "TM_FILENAME") == 0)
        return file;
    if (strcmp(nm, "TM_FILENAME_BASE") == 0) {
        const char *dot = strrchr(file, '.');

        snprintf(buf, bn, "%.*s", (int)(dot && dot != file ? (size_t)(dot - file) : strlen(file)),
                 file);
        return buf;
    }
    if (strcmp(nm, "TM_DIRECTORY") == 0) {
        if (slash)
            snprintf(buf, bn, "%.*s", (int)(slash == path ? 1 : (size_t)(slash - path)), path);
        return buf;
    }
    if (strcmp(nm, "TM_FILEPATH") == 0)
        return path ? path : "";
    if (strcmp(nm, "TM_SELECTED_TEXT") == 0 || strcmp(nm, "SELECTION") == 0)
        return v && v->selected ? v->selected : "";
    if (strcmp(nm, "CLIPBOARD") == 0)
        return v && v->clipboard ? v->clipboard : "";
    if (strcmp(nm, "TM_LINE_NUMBER") == 0 || strcmp(nm, "TM_LINE_INDEX") == 0) {
        if (v && v->line > 0)
            snprintf(buf, bn, "%ld", v->line - (nm[8] == 'I'));
        return buf;
    }
    if (strcmp(nm, "RANDOM") == 0) {
        snprintf(buf, bn, "%06d", rand() % 1000000);
        return buf;
    }
    return NULL;
}

/* From s[i] (a '/' of a transform) to the '}' that closes it. */
static size_t skip_close(const char *s, size_t i)
{
    int depth = 0;

    while (s[i]) {
        if (s[i] == '\\' && s[i + 1]) {
            i += 2;
        } else if (s[i] == '$' && s[i + 1] == '{') {
            depth++;
            i += 2;
        } else if (s[i] == '}') {
            if (depth == 0)
                return i;
            depth--;
            i++;
        } else {
            i++;
        }
    }
    return i;
}

static size_t read_num(const char *s, size_t i, int *num)
{
    size_t k = i;

    *num = 0;
    while (isdigit((unsigned char)s[k]) && k - i < 2)
        *num = *num * 10 + (s[k++] - '0');
    return k;
}

/* A place of number num, with the default d written there (or NULL). */
static void occur(Ps *p, int num, const SBuf *d, int depth, SBuf *o)
{
    size_t start = o->len;

    if (p->pass == 1) {
        if (d && d->len && !p->def[num]) {
            p->def[num] = xmalloc(d->len + 1);
            memcpy(p->def[num], d->p, d->len);
            p->def[num][d->len] = '\0';
        }
        if (d)
            sbuf_add(o, d->p, d->len);
        return;
    }
    if (p->def[num])
        sbuf_adds(o, p->def[num]);
    /* inside the default of another one it is only text */
    if (depth == 0 && p->nocc < SNIP_OCC) {
        p->occ[p->nocc].num = num;
        p->occ[p->nocc].off = start - p->base;
        p->occ[p->nocc].len = o->len - start;
        p->nocc++;
    }
}

/* What starts with the '$' at s[i]: returns where it ends, or i if it is a plain '$'. */
static size_t dollar(Ps *p, const char *s, size_t i, int depth, SBuf *o)
{
    char vb[64];
    size_t k, e;
    int num;

    if (isdigit((unsigned char)s[i + 1])) {
        k = read_num(s, i + 1, &num);
        occur(p, num, NULL, depth, o);
        return k;
    }
    if (var_start(s[i + 1])) {
        const char *v;

        for (k = i + 1; var_char(s[k]); k++)
            ;
        v = var_value(p->vars, s + i + 1, k - i - 1, vb, sizeof vb);
        if (!v)
            return i;
        sbuf_adds(o, v);
        return k;
    }
    if (s[i + 1] != '{')
        return i;
    k = i + 2;
    if (isdigit((unsigned char)s[k])) {
        SBuf d = SBUF_INIT;

        k = read_num(s, k, &num);
        if (s[k] == '}') {
            occur(p, num, NULL, depth, o);
            return k + 1;
        }
        if (s[k] == ':') {
            e = seq(p, s, k + 1, depth + 1, &d);
            occur(p, num, &d, depth, o);
            sbuf_free(&d);
            return s[e] ? e + 1 : e;
        }
        if (s[k] == '|') {
            int first = 1, items = 1;
            SBuf all = SBUF_INIT;

            /* without its "|}" it is not a choice, only text (it must not take the rest) */
            if (!strstr(s + k + 1, "|}"))
                return i;
            for (k++; s[k] && !(s[k] == '|' && s[k + 1] == '}'); k++) {
                if (s[k] == '\\' && s[k + 1]) {
                    if (first)
                        sbuf_add(&d, s + k + 1, 1);
                    sbuf_add(&all, s + k + 1, 1);
                    k++;
                } else if (s[k] == ',') {
                    first = 0;
                    items++;
                    sbuf_add(&all, "\x1f", 1);
                } else {
                    if (first)
                        sbuf_add(&d, s + k, 1);
                    sbuf_add(&all, s + k, 1);
                }
            }
            /* the list offered when Tab gets there */
            if (p->pass == 1 && !p->choff[num] && items > 1 && p->chlen + all.len < SNIP_CHOICES &&
                !memchr(all.p, '\n', all.len)) {
                memcpy(p->ch + p->chlen, all.p, all.len);
                p->choff[num] = p->chlen + 1;
                p->chlen += all.len;
                p->ch[p->chlen++] = '\0';
            }
            sbuf_free(&all);
            occur(p, num, &d, depth, o);
            sbuf_free(&d);
            return s[k] ? k + 2 : k;
        }
        if (s[k] == '/') {
            /* a transform: the text of the placeholder as it is */
            k = skip_close(s, k);
            occur(p, num, NULL, depth, o);
            return s[k] ? k + 1 : k;
        }
        return i;
    }
    if (var_start(s[k])) {
        size_t nb = k;
        const char *v;

        while (var_char(s[k]))
            k++;
        v = var_value(p->vars, s + nb, k - nb, vb, sizeof vb);
        if (s[k] == '}' && v) {
            sbuf_adds(o, v);
            return k + 1;
        }
        if (s[k] == ':') {
            SBuf d = SBUF_INIT;

            e = seq(p, s, k + 1, depth + 1, &d);
            if (v && *v)
                sbuf_adds(o, v);
            else
                sbuf_add(o, d.p, d.len);
            sbuf_free(&d);
            return s[e] ? e + 1 : e;
        }
        if (s[k] == '/') {
            e = skip_close(s, k);
            if (v)
                sbuf_adds(o, v);
            return s[e] ? e + 1 : e;
        }
    }
    return i;
}

/* The text from s[i] up to the end, or up to the '}' that closes a default (depth > 0). */
static size_t seq(Ps *p, const char *s, size_t i, int depth, SBuf *o)
{
    while (s[i]) {
        char c = s[i];
        size_t j;

        if (depth > 0 && c == '}')
            return i;
        if (p->vsc && c == '\\' && s[i + 1] && strchr("$}\\", s[i + 1])) {
            sbuf_add(o, s + i + 1, 1);
            i += 2;
        } else if (!p->vsc && c == '$' && s[i + 1] == '$') {
            sbuf_add(o, "$", 1);
            i += 2;
        } else if (c == '$' && (j = dollar(p, s, i, depth, o)) != i) {
            i = j;
        } else {
            sbuf_add(o, s + i, 1);
            i++;
        }
    }
    return i;
}

void snip_parse(const char *body, int vsc, const SnipVars *vars, SBuf *text, SnipStops *out)
{
    Ps p;
    SBuf tmp = SBUF_INIT;
    long idx[SNIP_NUMS];
    int k;
    size_t r;

    memset(&p, 0, sizeof p);
    p.vsc = vsc;
    p.vars = vars;
    p.pass = 1;
    seq(&p, body, 0, 0, &tmp);
    sbuf_free(&tmp);
    p.pass = 2;
    p.base = text->len;
    seq(&p, body, 0, 0, text);
    out->n = out->nm = 0;
    for (k = 0; k < SNIP_NUMS; k++)
        idx[k] = -1;
    /* visiting order: 1, 2, ..., 99, then 0; the first place of a number is its stop, the others
     * mirror it (one stop is kept for the end) */
    for (k = 1; k <= SNIP_NUMS; k++) {
        int num = k % SNIP_NUMS;

        for (r = 0; r < p.nocc; r++) {
            if (p.occ[r].num != num)
                continue;
            if (idx[num] < 0) {
                if (num != 0 && out->n >= SNIP_MAX - 1)
                    break;
                idx[num] = (long)out->n;
                out->stop[out->n].off = p.occ[r].off;
                out->stop[out->n].len = p.occ[r].len;
                out->stop[out->n].ch = p.choff[num];
                out->n++;
            } else if (num != 0 && out->nm < SNIP_MIRRORS) {
                out->mir[out->nm].off = p.occ[r].off;
                out->mir[out->nm].len = p.occ[r].len;
                out->mir[out->nm].of = (size_t)idx[num];
                out->nm++;
            }
        }
    }
    if (idx[0] < 0) {
        out->stop[out->n].off = text->len - p.base;
        out->stop[out->n].len = 0;
        out->stop[out->n].ch = 0;
        out->n++;
    }
    memcpy(out->choices, p.ch, p.chlen);
    for (k = 0; k < SNIP_NUMS; k++)
        free(p.def[k]);
}

int snip_adjust(SnipSession *s, size_t nlines_before, size_t nlines_now, size_t len_before,
                size_t len_now, size_t cy, size_t cx)
{
    size_t y, x, len;
    long delta = (long)len_now - (long)len_before;

    if (!s->on)
        return 0;
    y = s->stop[s->cur].y;
    x = s->stop[s->cur].x;
    len = s->stop[s->cur].len;
    if (nlines_now != nlines_before || cy != y)
        goto end;
    if (delta < 0 && len < (size_t)-delta)
        goto end;
    len = (size_t)((long)len + delta);
    if (cx < x || cx > x + len)
        goto end;
    s->stop[s->cur].len = len;
    if (delta != 0) {
        size_t old_end = x + (size_t)((long)len - delta), i;

        for (i = 0; i < s->n; i++)
            if (i != s->cur && s->stop[i].y == y && s->stop[i].x >= old_end)
                s->stop[i].x = (size_t)((long)s->stop[i].x + delta);
        for (i = 0; i < s->nm; i++)
            if (s->mir[i].y == y && s->mir[i].x >= old_end)
                s->mir[i].x = (size_t)((long)s->mir[i].x + delta);
    }
    return 1;
end:
    s->on = 0;
    return 0;
}

void snip_shift(SnipSession *s, size_t y, size_t x, long delta, size_t skip)
{
    size_t i;

    for (i = 0; i < s->n; i++)
        if (s->stop[i].y == y && s->stop[i].x >= x)
            s->stop[i].x = (size_t)((long)s->stop[i].x + delta);
    for (i = 0; i < s->nm; i++)
        if (i != skip && s->mir[i].y == y && s->mir[i].x >= x)
            s->mir[i].x = (size_t)((long)s->mir[i].x + delta);
}

/* ---- the files of snippets ---------------------------------------------- */

typedef struct {
    Snip *v;
    size_t n, cap;
} SnipList;

static char *user_dir;
static struct {
    int valid;
    char *lang, *root;
    unsigned long sig;
    SnipList l;
} cache;

static void list_free(SnipList *l)
{
    size_t i;

    for (i = 0; i < l->n; i++) {
        free(l->v[i].name);
        free(l->v[i].body);
        free(l->v[i].desc);
    }
    free(l->v);
    memset(l, 0, sizeof *l);
}

static long list_find(const SnipList *l, const char *name, size_t nn)
{
    size_t i;

    for (i = 0; i < l->n; i++)
        if (strlen(l->v[i].name) == nn && memcmp(l->v[i].name, name, nn) == 0)
            return (long)i;
    return -1;
}

static char *dupn(const char *s, size_t n)
{
    char *r = xmalloc(n + 1);

    memcpy(r, s, n);
    r[n] = '\0';
    return r;
}

/* One with the name of an earlier one takes its place. */
static void list_add(SnipList *l, const char *name, size_t nn, const char *desc, const char *body,
                     int vsc, int src)
{
    long at = list_find(l, name, nn);
    Snip *s;

    if (nn == 0)
        return;
    if (at >= 0) {
        s = &l->v[at];
        free(s->body);
        free(s->desc);
    } else {
        if (l->n == l->cap) {
            l->cap = l->cap ? l->cap * 2 : 32;
            l->v = xrealloc(l->v, l->cap * sizeof *l->v);
        }
        s = &l->v[l->n++];
        s->name = dupn(name, nn);
    }
    s->body = xstrdup(body);
    s->desc = desc && desc[0] ? xstrdup(desc) : NULL;
    s->vsc = vsc;
    s->src = src;
}

static void list_remove(SnipList *l, const char *name, size_t nn)
{
    long at = list_find(l, name, nn);

    if (at < 0)
        return;
    free(l->v[at].name);
    free(l->v[at].body);
    free(l->v[at].desc);
    memmove(l->v + at, l->v + at + 1, (l->n - (size_t)at - 1) * sizeof *l->v);
    l->n--;
}

void snip_reset(void)
{
    list_free(&cache.l);
    free(cache.lang);
    free(cache.root);
    cache.lang = cache.root = NULL;
    cache.valid = 0;
}

void snip_set_user_dir(const char *dir)
{
    free(user_dir);
    user_dir = dir ? xstrdup(dir) : NULL;
    snip_reset();
}

void snip_file_lang(const char *lang, char *out, size_t n)
{
    const char *slash = lang ? strchr(lang, '/') : NULL;

    snprintf(out, n, "%.*s", lang ? (int)(slash ? (size_t)(slash - lang) : strlen(lang)) : 0,
             lang ? lang : "");
}

/* The ids VS Code gives the language (php, shellscript, csharp, ...). */
static size_t vsc_ids(const char *flang, char ids[2][24])
{
    static const char *const map[][3] = {
        { "C", "c", "cpp" }, { "JavaScript", "javascript", "javascriptreact" },
        { "TypeScript", "typescript", "typescriptreact" }, { "Shell", "shellscript", NULL },
        { "C#", "csharp", NULL }, { "Batch", "bat", NULL }, { "JSON", "json", "jsonc" },
        { "CSS", "css", "scss" },
    };
    size_t i, k;

    if (!flang[0])
        return 0;
    for (i = 0; i < sizeof map / sizeof map[0]; i++)
        if (strcmp(map[i][0], flang) == 0) {
            snprintf(ids[0], sizeof ids[0], "%s", map[i][1]);
            if (!map[i][2])
                return 1;
            snprintf(ids[1], sizeof ids[1], "%s", map[i][2]);
            return 2;
        }
    for (k = 0; flang[k] && k + 1 < sizeof ids[0]; k++)
        ids[0][k] = (char)tolower((unsigned char)flang[k]);
    ids[0][k] = '\0';
    return 1;
}

enum { K_SNIP, K_JSON, K_CODE };

typedef struct {
    char *path;
    int src, kind;
} Src;

#define SRC_MAX 48

typedef struct {
    Src v[SRC_MAX];
    size_t n;
    unsigned long sig;
} Srcs;

static unsigned long fnv(unsigned long h, const void *p, size_t n)
{
    const unsigned char *s = p;
    size_t i;

    for (i = 0; i < n; i++)
        h = (h ^ s[i]) * 16777619UL;
    return h;
}

static void src_add(Srcs *ss, const char *dir, const char *name, int src, int kind)
{
    struct stat st;
    char path[PATH_MAX];
    long long t[3];

    if (ss->n >= SRC_MAX)
        return;
    snprintf(path, sizeof path, "%s/%s", dir, name);
    if (stat(path, &st) != 0 || !S_ISREG(st.st_mode))
        return;
    t[0] = (long long)SYS_MTIME(st).tv_sec;
    t[1] = (long long)SYS_MTIME(st).tv_nsec;
    t[2] = (long long)st.st_size;
    ss->sig = fnv(ss->sig, path, strlen(path) + 1);
    ss->sig = fnv(ss->sig, t, sizeof t);
    ss->v[ss->n].path = xstrdup(path);
    ss->v[ss->n].src = src;
    ss->v[ss->n].kind = kind;
    ss->n++;
}

static int name_cmp(const void *a, const void *b)
{
    return strcmp(*(char *const *)a, *(char *const *)b);
}

/* The files of a folder, in the order they are read (a later one wins): all.snippets, the
 * <id>.json of VS Code, *.code-snippets, <Language>.snippets. */
static void src_dir(Srcs *ss, const char *dir, int src, int full, const char *flang,
                    char ids[2][24], size_t nids)
{
    DIR *d;
    struct dirent *de;
    char **names = NULL, name[96];
    size_t n = 0, cap = 0, i;
    static const char ext[] = ".code-snippets";

    if (!dir)
        return;
    if (full) {
        src_add(ss, dir, "all.snippets", src, K_SNIP);
        for (i = 0; i < nids; i++) {
            snprintf(name, sizeof name, "%s.json", ids[i]);
            src_add(ss, dir, name, src, K_JSON);
        }
    }
    d = opendir(dir);
    while (d && (de = readdir(d)) != NULL) {
        size_t l = strlen(de->d_name);

        if (l <= sizeof ext - 1 || strcmp(de->d_name + l - (sizeof ext - 1), ext) != 0)
            continue;
        if (n == cap) {
            cap = cap ? cap * 2 : 8;
            names = xrealloc(names, cap * sizeof *names);
        }
        names[n++] = xstrdup(de->d_name);
    }
    if (d)
        closedir(d);
    if (n > 1)
        qsort(names, n, sizeof *names, name_cmp);
    for (i = 0; i < n; i++) {
        src_add(ss, dir, names[i], src, K_CODE);
        free(names[i]);
    }
    free(names);
    if (full && flang[0]) {
        snprintf(name, sizeof name, "%s.snippets", flang);
        src_add(ss, dir, name, src, K_SNIP);
    }
}

static char *read_all(const char *path, size_t *n)
{
    FILE *f = fopen(path, "rb");
    SBuf b = SBUF_INIT;
    char buf[4096];
    size_t got;

    *n = 0;
    if (!f)
        return NULL;
    while ((got = fread(buf, 1, sizeof buf, f)) > 0 && b.len < (2u << 20))
        sbuf_add(&b, buf, got);
    fclose(f);
    sbuf_add(&b, "", 1);
    *n = b.len - 1;
    return sbuf_steal(&b);
}

/* ---- .snippets ---- */

typedef struct {
    SnipList *l;
    int src;
} AddCtx;

/* The body of a .snippets file is checked: a ${ left open, too many placeholders. */
static int body_check(const char *b, size_t *at, const char **msg)
{
    size_t i, open = 0;
    int depth = 0, count = 0, num;
    char seen[SNIP_NUMS];

    memset(seen, 0, sizeof seen);
    for (i = 0; b[i]; i++) {
        if (b[i] == '$' && b[i + 1] == '$') {
            i++;
        } else if (b[i] == '$' && b[i + 1] == '{') {
            size_t at0 = i;

            if (depth++ == 0)
                open = i;
            i++;
            if (isdigit((unsigned char)b[i + 1])) {
                i = read_num(b, i + 1, &num) - 1;
                if (num && !seen[num]++)
                    count++;
                if (b[i + 1] == '|') {
                    const char *end = strstr(b + i + 2, "|}");

                    if (!end) {
                        *at = at0;
                        *msg = N_("a choice ${1|a,b|} must end with |}");
                        return -1;
                    }
                    i = (size_t)(end - b) + 1;
                    depth--;
                }
            }
        } else if (b[i] == '$' && isdigit((unsigned char)b[i + 1])) {
            i = read_num(b, i + 1, &num) - 1;
            if (num && !seen[num]++)
                count++;
        } else if (b[i] == '}' && depth > 0) {
            depth--;
        }
    }
    if (depth > 0) {
        *at = open;
        *msg = N_("a ${ is not closed");
        return -1;
    }
    if (count > SNIP_MAX - 1) {
        *at = 0;
        *msg = N_("more than 9 placeholders");
        return -1;
    }
    return 0;
}

/* Leading spaces of a body as tabs (a level each): the file may have been written with spaces,
 * and a tab is one level of the document the snippet goes in. A level is the smallest indentation
 * of two spaces or more (a single space is alignment, as in " * " of a comment). */
static void body_tabs(SBuf *b)
{
    size_t i = 0, unit = 0;
    SBuf o = SBUF_INIT;

    while (i < b->len) {
        size_t k = i;

        while (k < b->len && b->p[k] == ' ')
            k++;
        if (k - i >= 2 && k < b->len && b->p[k] != '\n' && (unit == 0 || k - i < unit))
            unit = k - i;
        while (k < b->len && b->p[k] != '\n')
            k++;
        i = k + 1;
    }
    if (unit == 0)
        return;
    for (i = 0; i < b->len;) {
        size_t k = i;

        while (k < b->len && b->p[k] == ' ')
            k++;
        while (k - i >= unit) {
            sbuf_add(&o, "\t", 1);
            i += unit;
        }
        while (i < b->len && b->p[i] != '\n')
            sbuf_add(&o, b->p + i++, 1);
        if (i < b->len)
            sbuf_add(&o, b->p + i++, 1);
    }
    sbuf_free(b);
    *b = o;
}

static size_t word(const char *s, size_t n, size_t i, size_t *start)
{
    while (i < n && (s[i] == ' ' || s[i] == '\t'))
        i++;
    *start = i;
    while (i < n && s[i] != ' ' && s[i] != '\t')
        i++;
    return i;
}

static int is_word(const char *s, size_t a, size_t b, const char *w)
{
    return b - a == strlen(w) && memcmp(s + a, w, b - a) == 0;
}

/* Reads a .snippets text, giving its snippets to l (if not NULL). Returns 0, or -1 with the first
 * error: the bad parts are left out, the rest is read. */
static int scan_snippets(const char *s, size_t n, SnipList *l, int src, size_t *eline,
                         const char **emsg)
{
    size_t i = 0, line = 0, start = 0, name0 = 0, name1 = 0;
    int in = 0, err = 0, bad = 0;
    SBuf body = SBUF_INIT, desc = SBUF_INIT;
    char *name = NULL;

#define FAIL(ln, m) do { if (!err) { *eline = (ln); *emsg = (m); } err = 1; } while (0)
    while (i < n) {
        const char *e = memchr(s + i, '\n', n - i);
        size_t end = e ? (size_t)(e - s) : n, len = end - i, a, b;
        const char *t = s + i;

        if (len > 0 && t[len - 1] == '\r')
            len--;
        if (in) {
            size_t r = len;

            while (r > 0 && (t[r - 1] == ' ' || t[r - 1] == '\t'))
                r--;
            if (r == 10 && memcmp(t, "endsnippet", 10) == 0) {
                size_t at;
                const char *m;

                in = 0;
                body_tabs(&body);
                sbuf_add(&body, "", 1);
                if (body_check(body.p, &at, &m) < 0) {
                    size_t k, nl = 0;

                    for (k = 0; k < at; k++)
                        nl += body.p[k] == '\n';
                    FAIL(start + 1 + nl, m);
                } else if (!bad && l) {
                    sbuf_add(&desc, "", 1);
                    list_add(l, name, strlen(name), desc.p, body.p, 0, src);
                }
                free(name);
                name = NULL;
                desc.len = 0;
            } else {
                if (body.len > 0 || line > start + 1)
                    sbuf_add(&body, "\n", 1);
                sbuf_add(&body, t, len);
            }
        } else {
            b = word(t, len, 0, &a);
            if (a == b) {
                desc.len = 0;
            } else if (t[a] == '#') {
                a++;
                while (a < len && (t[a] == ' ' || t[a] == '\t'))
                    a++;
                desc.len = 0;
                sbuf_add(&desc, t + a, len - a);
            } else if (is_word(t, a, b, "snippet")) {
                size_t r;

                name1 = word(t, len, b, &name0);
                bad = name0 == name1;
                if (bad)
                    FAIL(line, N_("a snippet needs a name"));
                name = dupn(t + name0, name1 - name0);
                while (name1 < len && (t[name1] == ' ' || t[name1] == '\t'))
                    name1++;
                r = len;
                while (r > name1 && (t[r - 1] == ' ' || t[r - 1] == '\t'))
                    r--;
                if (r - name1 >= 2 && t[name1] == '"' && t[r - 1] == '"') {
                    name1++;
                    r--;
                }
                if (r > name1) {
                    desc.len = 0;
                    sbuf_add(&desc, t + name1, r - name1);
                }
                in = 1;
                start = line;
                body.len = 0;
            } else if (is_word(t, a, b, "disable")) {
                size_t c0, c1 = word(t, len, b, &c0);

                if (c0 == c1)
                    FAIL(line, N_("disable needs a name"));
                while (c0 < c1) {
                    if (l)
                        list_remove(l, t + c0, c1 - c0);
                    c1 = word(t, len, c1, &c0);
                }
                desc.len = 0;
            } else if (is_word(t, a, b, "endsnippet")) {
                FAIL(line, N_("endsnippet without snippet"));
            } else {
                FAIL(line, N_("snippet, disable or a # comment was expected"));
            }
        }
        i = end + 1;
        line++;
    }
    if (in)
        FAIL(start, N_("snippet without endsnippet"));
#undef FAIL
    free(name);
    sbuf_free(&body);
    sbuf_free(&desc);
    return err ? -1 : 0;
}

int snip_check(const char *s, size_t n, size_t *line, const char **msg)
{
    return scan_snippets(s, n, NULL, 0, line, msg);
}

/* ---- VS Code's JSON ---- */

static int key_is(const SBuf *k, const char *w)
{
    return k->len == strlen(w) && memcmp(k->p, w, k->len) == 0;
}

static int scope_has(const SBuf *scope, char ids[2][24], size_t nids)
{
    size_t i = 0, k;

    while (i < scope->len) {
        size_t a, b;

        while (i < scope->len && (scope->p[i] == ',' || scope->p[i] == ' '))
            i++;
        a = i;
        while (i < scope->len && scope->p[i] != ',' && scope->p[i] != ' ')
            i++;
        b = i;
        for (k = 0; k < nids; k++)
            if (b - a == strlen(ids[k]) && memcmp(scope->p + a, ids[k], b - a) == 0)
                return 1;
    }
    return 0;
}

/* A file of VS Code: { "title": { "prefix": ..., "body": ..., "description": ..., "scope": ... } }.
 * scope (a .code-snippets file) keeps only the snippets of the language. */
static void read_vsc(SnipList *l, const char *s, size_t n, int src, int scoped, char ids[2][24],
                     size_t nids)
{
    JsonRd r;
    SBuf key = SBUF_INIT, str = SBUF_INIT, pre = SBUF_INIT, body = SBUF_INIT, desc = SBUF_INIT;
    SBuf title = SBUF_INIT, scope = SBUF_INIT;
    int t;

    json_rd_init(&r, s, n);
    if (json_rd_next(&r, &str) != JT_OBJ)
        goto out;
    while (json_rd_next(&r, &title) == JT_STR) {
        int has_body = 0, has_scope = 0;
        size_t i;

        t = json_rd_next(&r, &str);
        if (t != JT_OBJ) {
            json_rd_skip(&r, t);
            continue;
        }
        pre.len = body.len = desc.len = scope.len = 0;
        while (json_rd_next(&r, &key) == JT_STR) {
            t = json_rd_next(&r, &str);
            if (key_is(&key, "prefix") || key_is(&key, "body")) {
                int is_pre = key.p[0] == 'p';
                SBuf *o = is_pre ? &pre : &body;

                if (t == JT_STR) {
                    sbuf_add(o, str.p, str.len);
                    sbuf_add(o, is_pre ? "" : "\n", 1);
                } else if (t == JT_ARR) {
                    while ((t = json_rd_next(&r, &str)) != JT_ARR_END && t != JT_END) {
                        if (t == JT_STR) {
                            sbuf_add(o, str.p, str.len);
                            sbuf_add(o, is_pre ? "" : "\n", 1);
                        } else {
                            json_rd_skip(&r, t);
                        }
                    }
                } else {
                    json_rd_skip(&r, t);
                    continue;
                }
                if (!is_pre)
                    has_body = 1;
            } else if (key_is(&key, "description") && t == JT_STR) {
                desc.len = 0;
                sbuf_add(&desc, str.p, str.len);
            } else if (key_is(&key, "scope") && t == JT_STR) {
                scope.len = 0;
                sbuf_add(&scope, str.p, str.len);
                has_scope = 1;
            } else {
                json_rd_skip(&r, t);
            }
        }
        if (!has_body || (scoped && has_scope && !scope_has(&scope, ids, nids)) || !l)
            continue;
        if (body.len > 0)
            body.len--;                         /* the newline after the last line */
        sbuf_add(&body, "", 1);
        if (desc.len == 0)
            sbuf_add(&desc, title.p, title.len);
        sbuf_add(&desc, "", 1);
        for (i = 0; i < pre.len; i += strlen(pre.p + i) + 1)
            list_add(l, pre.p + i, strlen(pre.p + i), desc.p, body.p, 1, src);
    }
out:
    sbuf_free(&key);
    sbuf_free(&str);
    sbuf_free(&pre);
    sbuf_free(&body);
    sbuf_free(&desc);
    sbuf_free(&title);
    sbuf_free(&scope);
}

static char *project_snip_dir(const char *root, const char *sub)
{
    size_t n = strlen(root) + strlen(sub) + 2;
    char *d = xmalloc(n);

    snprintf(d, n, "%s/%s", root, sub);
    return d;
}

const Snip *snip_for(const char *lang, const char *docpath, size_t *n)
{
    char flang[64], ids[2][24];
    size_t nids, i;
    char *root = docpath ? cfgsave_project_root(docpath) : NULL, *vs = NULL, *xs = NULL;
    Srcs ss;

    snip_file_lang(lang, flang, sizeof flang);
    nids = vsc_ids(flang, ids);
    ss.n = 0;
    ss.sig = 2166136261UL;
    src_dir(&ss, user_dir, SNIP_USER, 1, flang, ids, nids);
    if (root) {
        vs = project_snip_dir(root, ".vscode");
        xs = project_snip_dir(root, ".xted-snippets");
        src_dir(&ss, vs, SNIP_PROJECT, 0, flang, ids, nids);
        src_dir(&ss, xs, SNIP_PROJECT, 1, flang, ids, nids);
    }
    if (!(cache.valid && cache.sig == ss.sig && strcmp(cache.lang, flang) == 0 &&
          strcmp(cache.root, root ? root : "") == 0)) {
        size_t nb, k;
        const SnipDef *b = snip_lang(lang, &nb);

        snip_reset();
        cache.lang = xstrdup(flang);
        cache.root = xstrdup(root ? root : "");
        cache.sig = ss.sig;
        cache.valid = 1;
        for (k = 0; k < nb; k++)
            list_add(&cache.l, b[k].name, strlen(b[k].name), NULL, b[k].body, 0, SNIP_BUILTIN);
        for (i = 0; i < ss.n; i++) {
            size_t tn, line;
            const char *msg;
            char *t = read_all(ss.v[i].path, &tn);

            if (!t)
                continue;
            if (ss.v[i].kind == K_SNIP)
                scan_snippets(t, tn, &cache.l, ss.v[i].src, &line, &msg);
            else
                read_vsc(&cache.l, t, tn, ss.v[i].src, ss.v[i].kind == K_CODE, ids, nids);
            free(t);
        }
    }
    for (i = 0; i < ss.n; i++)
        free(ss.v[i].path);
    free(root);
    free(vs);
    free(xs);
    *n = cache.l.n;
    return cache.l.v;
}

char *snip_file_path(int src, const char *lang, const char *docpath)
{
    char flang[64], *dir, *path;
    size_t n;

    snip_file_lang(lang, flang, sizeof flang);
    if (!flang[0])
        snprintf(flang, sizeof flang, "all");
    if (src == SNIP_USER) {
        if (!user_dir)
            return NULL;
        dir = xstrdup(user_dir);
    } else {
        char *root = docpath ? cfgsave_project_root(docpath) : NULL;

        if (!root)
            return NULL;
        dir = project_snip_dir(root, ".xted-snippets");
        free(root);
    }
    n = strlen(dir) + strlen(flang) + 16;
    path = xmalloc(n);
    snprintf(path, n, "%s/%s.snippets", dir, flang);
    free(dir);
    return path;
}
