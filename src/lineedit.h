#ifndef XTED_LINEEDIT_H
#define XTED_LINEEDIT_H

#include "term.h"

#include <stddef.h>

/* What a key did to a field: nothing (not a key of the field), moved the cursor, changed the
 * text. */
enum { LE_NONE, LE_MOVED, LE_CHANGED };

/* A text field of one line: s holds len bytes and a NUL within cap, cur is the byte of the
 * cursor. Arrows (Ctrl: by word), Home, End, Backspace and Del (Ctrl: a word), printable
 * characters at the cursor. */
int le_key(char *s, size_t cap, size_t *len, size_t *cur, Key k);
/* Puts t at the cursor, up to its first line end: tabs become spaces, other control characters
 * are left out, and what does not fit in cap is dropped. LE_CHANGED or LE_NONE. */
int le_insert(char *s, size_t cap, size_t *len, size_t *cur, const char *t, size_t n);

#endif
