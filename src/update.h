#ifndef XTED_UPDATE_H
#define XTED_UPDATE_H

#include <stddef.h>

/* The newest release of xted, asked to GitHub at most once a day (UPD_EVERY_S): the list of
 * the files of the release, SHA256SUMS, names it ("xted-0.22.0-linux-x86_64"). No terminal and
 * no Editor here. */

#define UPD_EVERY_S (24L * 60 * 60)

typedef struct {
    long long checked;      /* when GitHub last answered (seconds since the epoch), 0: never */
    char latest[32];        /* the version it gave, "" if none */
} UpdState;

/* The highest version named in a SHA256SUMS text, in out. Returns 0 if there is none. */
int upd_parse(const char *s, size_t n, char *out, size_t cap);
/* Compares two versions number by number ("0.10.0" > "0.9.2"): <0, 0, >0. */
int upd_cmp(const char *a, const char *b);
/* Reads the state file; a missing or malformed one gives a state never checked. */
void upd_load(const char *file, UpdState *st);
/* Writes it through a new file and a rename. 0 on success. */
int upd_save(const char *file, const UpdState *st);
/* The shell command that prints SHA256SUMS of the latest release of repo (its https address);
 * malloc'ed. */
char *upd_command(const char *repo);
/* The shell commands that install version ver of the package xted came from, indented lines;
 * mark is the line of share/xted/package ("deb xted_@_amd64.deb": format, file with @ for the
 * version). malloc'ed, NULL if mark is not valid. */
char *upd_package_cmd(const char *mark, const char *repo, const char *ver);

#endif
