#ifndef XTED_FORMAT_H
#define XTED_FORMAT_H

#include "util.h"

#include <limits.h>
#include <stddef.h>

/* Formatting with an external program (the "format" key of a language): the text goes to its
 * stdin and comes back on its stdout, or, with %t in the command, through a temporary file next
 * to the document that the program rewrites (pint, php-cs-fixer). "auto" picks the formatter that
 * the project declares with its own configuration files. No terminal, no Editor. */

typedef struct {
    char cmd[PATH_MAX + 256];   /* %f the file, %t the temporary file, %% a percent sign */
    char cwd[PATH_MAX];         /* where it runs: the project's folder */
    char why[160];              /* for "auto": the file that chose it ("pint.json") */
    char name[64];              /* the program, for the messages */
} FmtCmd;

enum { FMT_OK = 0, FMT_MISSING = -1, FMT_TIMEOUT = -2, FMT_FAILED = -3, FMT_ERROR = -4 };
#define FMT_TIMEOUT_MS 10000

/* The formatter of a document: setting is its "format" ("" or "off": none, "auto", a command),
 * lang its language, path its file, root the folder commands run in. 1 with c filled if any. */
int fmt_choose(const char *setting, const char *lang, const char *path, const char *root,
               FmtCmd *c);
/* The formatters xted knows for lang ("Formatter…"): commands as "format =" takes them, at most
 * max in out. Returns how many. */
size_t fmt_presets(const char *lang, const char **out, size_t max);
/* Runs c on text for the file path. FMT_OK with the formatted text in out; otherwise text is to
 * be kept, and err has the first line of what the program said (FMT_FAILED). */
int fmt_run(const FmtCmd *c, const char *path, const char *text, size_t n, SBuf *out, char *err,
            size_t ecap);

#endif
