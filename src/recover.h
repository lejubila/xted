#ifndef XTED_RECOVER_H
#define XTED_RECOVER_H

#include <stddef.h>

/* Copies of the files changed and not saved, for after a crash (the key "recover"): in
 * $XDG_STATE_HOME/xted/recover/ (%LOCALAPPDATA%\xted\recover on Windows) a copy <key>.txt and a
 * lock <key>.lock a file, the key being a hash of its absolute path. The xted that has the file
 * open holds its lock, so a copy whose lock is free was left by an xted that ended without
 * saving or discarding the changes (a crash, the terminal closed): an orphan. The same lock tells
 * that the file is open in another xted. */

#define RECOVER_KEY 17          /* 16 hex digits and the NUL */

typedef struct {
    char *path;                 /* the file (malloc'd) */
    long long when;             /* when the copy was written, seconds since the epoch */
    long long mtime, size;      /* the file on disk when it was read; -1: not known */
    size_t y, x;                /* the cursor (hex: y is its byte) */
    int hex;                    /* the copy is the bytes of the hex editor, not a text */
} RecoverInfo;

/* The key of path (made absolute): 0, or -1 when it cannot have one (a newline in it). */
int recover_key(const char *path, char key[RECOVER_KEY]);
/* Takes the lock of key for this xted: 0 (also when it holds it already), or -1 when another
 * xted holds it. */
int recover_lock(const char *key);
/* Lets the lock go; with drop the copy goes too. The lock's file goes when no copy is left. */
void recover_unlock(const char *key, int drop);
/* 1 when this xted holds the lock of key. */
int recover_held(const char *key);
/* The copy of key, written so that a crash leaves the old one or the new one whole. */
int recover_write(const char *key, const RecoverInfo *in, const char *text, size_t n);
/* The copy of key: its information and, when text is not NULL, its text (malloc'd, *n bytes).
 * -1 when there is none or it cannot be read. */
int recover_read(const char *key, RecoverInfo *out, char **text, size_t *n);
void recover_info_free(RecoverInfo *ri);
void recover_remove(const char *key);
/* The keys of the orphan copies: n of them, RECOVER_KEY bytes each (malloc'd), or NULL. */
char *recover_orphans(size_t *n);
/* Lets every lock go, leaving the copies (the end of xted). */
void recover_release_all(void);

#endif
