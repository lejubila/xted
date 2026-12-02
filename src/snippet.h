#ifndef XTED_SNIPPET_H
#define XTED_SNIPPET_H

#include "util.h"

#include <stddef.h>

#define SNIP_MAX 10             /* the stops of a snippet, $0 included */
#define SNIP_MIRRORS 16         /* the other places of the same number */
#define SNIP_CHOICES 512        /* the bytes of the items of the choices of a snippet */

/* A snippet is a name and a body. In the body: $1..$99 and ${1:default} are placeholders visited
 * in order with Tab, $0 (or ${0:text}) is where the cursor ends, "$$" is a literal dollar. A
 * snippet with no $0 ends at its end. The same number written again is a mirror: it shows what
 * is typed in the first one. ${1|a,b|} is a choice (its first item is the default, the others
 * are offered in the popup when the session gets there),
 * $TM_FILENAME, ${CURRENT_YEAR} and the other variables of VS Code are filled in, and a
 * placeholder written inside another is only its text. */
typedef struct {
    const char *name;
    const char *body;
} SnipDef;

/* Built-in snippets of a language (by Syntax name); NULL, *n = 0 if none. */
const SnipDef *snip_lang(const char *lang, size_t *n);

/* The variables a body may use, with what they are (English, for tr()). */
typedef struct {
    const char *name, *what;
} SnipVarDef;

const SnipVarDef *snip_vars(size_t *n);

enum { SNIP_BUILTIN, SNIP_USER, SNIP_PROJECT };

typedef struct {
    char *name, *body;
    char *desc;                 /* NULL when it has none */
    int vsc;                    /* the body is VS Code's: \$ \} \\ are escapes, "$$" is not */
    int src;                    /* SNIP_*: where it comes from */
} Snip;

/* The folder of the user's snippets (<config>/snippets), or NULL. */
void snip_set_user_dir(const char *dir);
/* The snippets for a document in lang (its path may be NULL): the built-in ones, then those of
 * the user's folder, then those of the project's (the .code-snippets files of .vscode, then
 * .xted-snippets); one with the name of an earlier one takes its place. Files are read again
 * when they change. Valid until the next call. */
const Snip *snip_for(const char *lang, const char *docpath, size_t *n);
/* Forgets what was read (the next snip_for reads the files again). */
void snip_reset(void);

/* The name of the .snippets file of a language: lang up to a "/" (PHP/HTML has PHP's). */
void snip_file_lang(const char *lang, char *out, size_t n);
/* The .snippets file of lang for the user (src SNIP_USER) or for the project of docpath
 * (SNIP_PROJECT), malloc'ed; NULL if there is no such folder. */
char *snip_file_path(int src, const char *lang, const char *docpath);

/* Checks a .snippets text. Returns 0, or -1 with the line (from 0) and the message (English, for
 * tr()) of the first error. */
int snip_check(const char *s, size_t n, size_t *line, const char **msg);

/* What the variables of a body stand for when it is expanded (any field may be NULL). */
typedef struct {
    const char *path;           /* the document */
    const char *selected;       /* the text that was selected */
    const char *clipboard;
    long line;                  /* the cursor's, from 1 (0: unknown) */
} SnipVars;

/* Stops of an expanded snippet as byte offsets in the plain text, in visiting order; the mirrors
 * with the stop they copy. */
typedef struct {
    size_t off, len;
    size_t ch;                  /* a choice: its items start at choices[ch - 1]; 0: none */
} SnipStop;

/* The items of a choice are separated by '\x1f' and end with '\0' (only choices of two items or
 * more, all on one line, that fit). */
typedef struct {
    SnipStop stop[SNIP_MAX];
    size_t n;
    struct { size_t off, len, of; } mir[SNIP_MIRRORS];
    size_t nm;
    char choices[SNIP_CHOICES];
} SnipStops;

/* Expands body into plain text (appended to text) and its stops; vars may be NULL. */
void snip_parse(const char *body, int vsc, const SnipVars *vars, SBuf *text, SnipStops *out);

/* A running session: the stops and the mirrors as positions in the buffer. */
typedef struct {
    int on;
    struct { size_t y, x, len, ch; } stop[SNIP_MAX];
    size_t n, cur;
    struct { size_t y, x, len, of; } mir[SNIP_MIRRORS];
    size_t nm;
    char choices[SNIP_CHOICES];     /* as in SnipStops */
} SnipSession;

/* After a key that may have edited line cy (now cursor cx), with the line count and the
 * length of the current stop's line before and after: keeps the stops in step.
 * Returns 0, and ends the session, if the edit left the current stop. */
int snip_adjust(SnipSession *s, size_t nlines_before, size_t nlines_now, size_t len_before,
                size_t len_now, size_t cy, size_t cx);
/* A change of delta bytes (negative: removed) ending at byte x of line y, outside the current
 * stop (a mirror rewritten): moves the stops and mirrors from x on, but not mirror skip. */
void snip_shift(SnipSession *s, size_t y, size_t x, long delta, size_t skip);

#endif
