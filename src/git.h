#ifndef XTED_GIT_H
#define XTED_GIT_H

#include <stddef.h>
#include <stdint.h>

#include "util.h"

/* Marks of Line.git. */
enum { GIT_NONE = 0, GIT_ADD = 1, GIT_MOD = 2, GIT_DEL = 3 };

/* Reads the hunk headers of a `git diff -U0` and marks the lines (0-based, nlines of them):
 * added, modified, and for a pure deletion the line above it. */
void git_parse_diff(const char *diff, size_t n, uint8_t *marks, size_t nlines);

/* Marks of the file at path against HEAD (the index in a repository without commits), as it is
 * on disk. Returns 1 with *marks (malloc'ed, nlines bytes), 0 if the file is not tracked by a
 * repository, -1 if git cannot be run. */
int git_file_marks(const char *path, size_t nlines, uint8_t **marks);

/* The commit of one line, from git blame --porcelain. */
typedef struct {
    char hash[41];
    char author[128];
    char summary[256];
    long long time;         /* seconds since 1970 */
    int tz;                 /* the author's offset from UTC, in minutes */
    int uncommitted;        /* the line is not in a commit yet (a zero hash) */
} GitBlame;

/* Reads the first entry of a git blame --porcelain. Returns 0 if it is not one. */
int git_parse_blame(const char *s, size_t n, GitBlame *b);
/* "2026-10-12", in the author's time zone. */
void git_blame_date(const GitBlame *b, char *out, size_t cap);
/* The commit of line (1-based) of text, the buffer of path (unsaved changes count). Returns 1,
 * 0 if the file is not tracked by a repository, -1 if git cannot be run, -2 with err if it
 * failed. */
int git_blame_line(const char *path, const char *text, size_t n, size_t line, GitBlame *out,
                   char *err, size_t ecap);

/* The unified diff from the file at HEAD to text (the buffer of path), with label as the name
 * in its header; out is empty when there is no difference. A file not in HEAD yet has every
 * line added. Returns like git_blame_line. */
int git_diff_head(const char *path, const char *text, size_t n, const char *label, SBuf *out,
                  char *err, size_t ecap);
/* The line (0-based) of the new file that line y of a unified diff stands for, -1 before the
 * first hunk. A removed line gives the line where it was. */
long git_diff_line(const char *text, size_t n, size_t y);

#endif
