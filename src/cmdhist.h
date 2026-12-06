#ifndef XTED_CMDHIST_H
#define XTED_CMDHIST_H

#include <stddef.h>

/* The commands run last with Alt+R and Alt+K (kinds CMDS_RUN and CMDS_FILTER of config.h),
 * newest first, at most CMDHIST_MAX of each: one line "kind<TAB>command" each in
 * $XDG_STATE_HOME/xted/commands. No terminal, no Editor. */

#define CMDHIST_MAX 10

/* The commands of a kind in file, newest first: at most max, malloc'ed, in out. */
size_t cmdhist_load(const char *file, int kind, char **out, size_t max);
/* Reads the file again (another xted may have written it), puts cmd at the top of its kind
 * (add) or takes it away, writes through a new file and a rename. 0 on success. */
int cmdhist_note(const char *file, int kind, const char *cmd, int add);

#endif
