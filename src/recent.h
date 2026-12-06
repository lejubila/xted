#ifndef XTED_RECENT_H
#define XTED_RECENT_H

#include <stddef.h>

/* The files opened last, in any folder, newest first: one line per file in
 * $XDG_STATE_HOME/xted/recent, with where the cursor was. */

#define RECENT_MAX 100

typedef struct {
    char *path;             /* absolute */
    size_t y, x;            /* line and byte of the cursor */
} RecentEntry;

typedef struct {
    RecentEntry *e;
    size_t n, cap;
} Recent;

/* The file of the list (its folder is made when missing); malloc'ed, NULL if there is no home. */
char *recent_file(void);
/* The same for another file of the state folder ("commands"). */
char *recent_state_file(const char *name);
/* Reads the list; a missing or malformed file gives an empty one. */
void recent_load(const char *file, Recent *r);
/* path at the top (once). pos (line, byte) updates the cursor; NULL keeps the one it had. */
void recent_put(Recent *r, const char *path, const size_t *pos);
/* Writes the first RECENT_MAX through a new file and a rename. 0 on success. */
int recent_save(const char *file, const Recent *r);
/* What each xted does: reads the file again (another xted may have written it), puts path,
 * writes. 0 on success. */
int recent_note(const char *file, const char *path, const size_t *pos);
void recent_free(Recent *r);

#endif
