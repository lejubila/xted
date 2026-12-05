#include "lineedit.h"
#include "utf8.h"

#include <stdint.h>
#include <string.h>

static int word_at(const char *s, size_t len, size_t i)
{
    uint32_t cp;

    utf8_decode(s + i, len - i, &cp);
    return cp_is_word(cp);
}

static size_t word_left(const char *s, size_t len, size_t i)
{
    while (i > 0 && !word_at(s, len, utf8_prev(s, i)))
        i = utf8_prev(s, i);
    while (i > 0 && word_at(s, len, utf8_prev(s, i)))
        i = utf8_prev(s, i);
    return i;
}

static size_t word_right(const char *s, size_t len, size_t i)
{
    while (i < len && !word_at(s, len, i))
        i = utf8_next(s, len, i);
    while (i < len && word_at(s, len, i))
        i = utf8_next(s, len, i);
    return i;
}

static void cut(char *s, size_t *len, size_t a, size_t b)
{
    memmove(s + a, s + b, *len - b + 1);
    *len -= b - a;
}

int le_insert(char *s, size_t cap, size_t *len, size_t *cur, const char *t, size_t n)
{
    size_t i = 0, at = *cur;

    if (at > *len)
        at = *len;
    while (i < n && t[i] != '\n' && t[i] != '\r') {
        uint32_t cp;
        int w = utf8_decode(t + i, n - i, &cp);
        char b[4];
        int bn;

        i += (size_t)w;
        if (cp == '\t')
            cp = ' ';
        if (cp < 0x20 || cp == 0x7F || (cp >= 0x80 && cp < 0xA0))
            continue;
        bn = utf8_encode(cp, b);
        if (*len + (size_t)bn >= cap)
            break;
        memmove(s + at + bn, s + at, *len - at + 1);
        memcpy(s + at, b, (size_t)bn);
        *len += (size_t)bn;
        at += (size_t)bn;
    }
    if (at == *cur)
        return LE_NONE;
    *cur = at;
    return LE_CHANGED;
}

int le_key(char *s, size_t cap, size_t *len, size_t *cur, Key k)
{
    size_t c = *cur < *len ? *cur : *len, to;
    int ctrl = (k.mods & MOD_CTRL) != 0;

    if (k.mods & MOD_ALT)
        return LE_NONE;
    switch (k.code) {
    case KEY_LEFT:
        *cur = ctrl ? word_left(s, *len, c) : grapheme_prev(s, *len, c);
        return LE_MOVED;
    case KEY_RIGHT:
        *cur = ctrl ? word_right(s, *len, c) : grapheme_next(s, *len, c);
        return LE_MOVED;
    case KEY_HOME:
        *cur = 0;
        return LE_MOVED;
    case KEY_END:
        *cur = *len;
        return LE_MOVED;
    case KEY_BACKSPACE:
    case 8:
        if (c == 0)
            return LE_MOVED;
        to = ctrl ? word_left(s, *len, c) : utf8_prev(s, c);
        cut(s, len, to, c);
        *cur = to;
        return LE_CHANGED;
    case KEY_DEL:
        if (c == *len)
            return LE_MOVED;
        to = ctrl ? word_right(s, *len, c) : grapheme_next(s, *len, c);
        cut(s, len, c, to);
        *cur = c;
        return LE_CHANGED;
    default:
        break;
    }
    if (k.code >= 0x20 && k.code < KEY_SPECIAL && k.code != 0x7F &&
        !(k.code >= 0x80 && k.code < 0xA0) && !ctrl) {
        char b[4];
        int n = utf8_encode(k.code, b);

        *cur = c;
        return le_insert(s, cap, len, cur, b, (size_t)n) == LE_CHANGED ? LE_CHANGED : LE_MOVED;
    }
    return LE_NONE;
}
