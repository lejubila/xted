#include "macro.h"
#include "commands.h"
#include "i18n.h"
#include "keymap.h"
#include "utf8.h"
#include "util.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void macro_add(Macro *m, Key k, const char *text, size_t tn)
{
    if (m->n == m->cap) {
        m->cap = m->cap ? m->cap * 2 : 64;
        m->v = xrealloc(m->v, m->cap * sizeof *m->v);
    }
    m->v[m->n].key = k;
    m->v[m->n].text = NULL;
    if (text) {
        m->v[m->n].text = xmalloc(tn + 1);
        memcpy(m->v[m->n].text, text, tn);
        m->v[m->n].text[tn] = '\0';
    }
    m->n++;
}

void macro_cut(Macro *m, size_t n)
{
    while (m->n > n)
        free(m->v[--m->n].text);
}

void macro_free(Macro *m)
{
    macro_cut(m, 0);
    free(m->v);
    memset(m, 0, sizeof *m);
}

void macro_copy(Macro *dst, const Macro *src)
{
    size_t i;

    macro_cut(dst, 0);
    for (i = 0; i < src->n; i++)
        macro_add(dst, src->v[i].key, src->v[i].text,
                  src->v[i].text ? strlen(src->v[i].text) : 0);
}

/* A character typed: what goes on a "type" line. */
static int typed(Key k)
{
    return k.mods == 0 && k.code >= 0x20 && k.code < KEY_SPECIAL && k.code != KEY_BACKSPACE;
}

void macro_format(const Macro *m, char **out, size_t *n)
{
    SBuf o = SBUF_INIT;
    size_t i;

    sbuf_adds(&o, "# xted macro\n");
    for (i = 0; i < m->n; i++) {
        Key k = m->v[i].key;
        char spec[48], err[160];
        Key back;

        if (typed(k)) {
            sbuf_adds(&o, "type ");
            for (; i < m->n && typed(m->v[i].key); i++) {
                char u[4];

                sbuf_add(&o, u, (size_t)utf8_encode(m->v[i].key.code, u));
            }
            i--;
        } else if (k.code == KEY_PASTE) {
            const char *t = m->v[i].text ? m->v[i].text : "";

            sbuf_adds(&o, "paste ");
            for (; *t; t++) {
                if (*t == '\n')
                    sbuf_adds(&o, "\\n");
                else if (*t == '\t')
                    sbuf_adds(&o, "\\t");
                else if (*t == '\\')
                    sbuf_adds(&o, "\\\\");
                else
                    sbuf_add(&o, t, 1);
            }
        } else if (k.code == KEY_CMD && k.mods >= 0 && (size_t)k.mods < ncommands) {
            sbuf_addf(&o, "cmd %s", commands[k.mods].id);
        } else {
            key_format(k, 0, spec, sizeof spec);
            /* a key that would not be read back the same: its numbers */
            if (key_parse(spec, &back, err, sizeof err) < 0 ||
                key_norm(back).code != key_norm(k).code || key_norm(back).mods != key_norm(k).mods)
                sbuf_addf(&o, "raw %lu %d", (unsigned long)k.code, k.mods);
            else
                sbuf_adds(&o, spec);
        }
        sbuf_add(&o, "\n", 1);
    }
    *out = o.p ? o.p : xstrdup("");
    *n = o.len;
}

int macro_parse(Macro *m, const char *s, size_t n, size_t *line, char *err, size_t errn)
{
    size_t pos = 0;

    macro_cut(m, 0);
    *line = 0;
    while (pos < n) {
        size_t len = 0, i;
        char *l;
        Key k;

        while (pos + len < n && s[pos + len] != '\n')
            len++;
        l = xmalloc(len + 1);
        memcpy(l, s + pos, len);
        l[len] = '\0';
        pos += len + 1;
        if (len > 0 && l[len - 1] == '\r')
            l[--len] = '\0';
        ++*line;
        memset(&k, 0, sizeof k);
        if (len == 0 || l[0] == '#') {
            /* nothing */
        } else if (strncmp(l, "type ", 5) == 0) {
            for (i = 5; i < len;) {
                uint32_t cp;

                i += (size_t)utf8_decode(l + i, len - i, &cp);
                k.code = cp;
                macro_add(m, k, NULL, 0);
            }
        } else if (strncmp(l, "paste ", 6) == 0) {
            SBuf t = SBUF_INIT;

            for (i = 6; i < len; i++) {
                if (l[i] == '\\' && i + 1 < len) {
                    i++;
                    sbuf_add(&t, l[i] == 'n' ? "\n" : l[i] == 't' ? "\t" : l + i, 1);
                } else {
                    sbuf_add(&t, l + i, 1);
                }
            }
            k.code = KEY_PASTE;
            macro_add(m, k, t.p ? t.p : "", t.len);
            sbuf_free(&t);
        } else if (strncmp(l, "cmd ", 4) == 0) {
            int c = command_by_id(l + 4);

            if (c < 0) {
                snprintf(err, errn, tr("unknown command «%s»"), l + 4);
                free(l);
                return -1;
            }
            k.code = KEY_CMD;
            k.mods = c;
            macro_add(m, k, NULL, 0);
        } else if (strncmp(l, "raw ", 4) == 0) {
            unsigned long code;
            int mods;

            if (sscanf(l + 4, "%lu %d", &code, &mods) != 2) {
                snprintf(err, errn, tr("invalid key «%s»"), l);
                free(l);
                return -1;
            }
            k.code = (uint32_t)code;
            k.mods = mods;
            macro_add(m, k, NULL, 0);
        } else if (key_parse(l, &k, err, errn) == 0) {
            macro_add(m, k, NULL, 0);
        } else {
            free(l);
            return -1;
        }
        free(l);
    }
    return 0;
}
