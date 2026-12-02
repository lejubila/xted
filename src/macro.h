#ifndef XTED_MACRO_H
#define XTED_MACRO_H

#include "term.h"

#include <stddef.h>

/* A keyboard macro: the keys as they came, with the text of a paste. */
typedef struct {
    Key key;
    char *text;             /* KEY_PASTE: what was pasted (NUL-terminated), else NULL */
} MacroStep;

typedef struct {
    MacroStep *v;
    size_t n, cap;
} Macro;

void macro_add(Macro *m, Key k, const char *text, size_t tn);
/* Keeps the first n steps. */
void macro_cut(Macro *m, size_t n);
void macro_copy(Macro *dst, const Macro *src);
void macro_free(Macro *m);

/* The text of a .macro file, one step a line: "type <text>" for what was typed, "paste <text>"
 * (\n \t \\ escaped), "cmd <id>" for a command button, "raw <code> <mods>" for a key with no
 * name, any other line a key as in [keys]; "#" starts a comment line. */
void macro_format(const Macro *m, char **out, size_t *n);
/* Reads such a text into m (emptied first). Returns 0, or -1 with the line (from 1) and err. */
int macro_parse(Macro *m, const char *s, size_t n, size_t *line, char *err, size_t errn);

#endif
