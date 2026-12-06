#ifndef XTED_HEX_H
#define XTED_HEX_H

#include <stddef.h>

/* The bytes of a file for the hex editor, exactly as they are on disk (no decoding, no line
 * ends): a gap buffer, so that inserting and deleting at the cursor stay cheap. A file larger
 * than the limit given to hex_load is not read into memory: it is read with pread, a window at
 * a time, and cannot be changed (big). No terminal, no Editor. */

#define HEX_MEM_MAX ((size_t)64 << 20)

/* One change: at off, the bytes old (nold) became new (nnew). Changes of a group are undone
 * together. */
typedef struct {
    size_t off, nold, nnew;
    unsigned char *old, *new_;
    unsigned group;
} HexOp;

typedef struct HexBuf {
    unsigned char *p;           /* the gap buffer: [0, gap0) and [gap1, cap) are the bytes */
    size_t cap, gap0, gap1;
    int big;                    /* read-only, through fd */
    int fd;
    size_t size;                /* big: the size of the file */
    unsigned char *win;         /* big: the window read last */
    size_t win_off, win_len;
    HexOp *ops;                 /* undo log: ops[0, cur) are done, ops[cur, nops) undone */
    size_t nops, opcap, cur, saved_at;
    unsigned group;             /* the group of the next change */
    int open;                   /* the last change may take the next one in its group */
    unsigned long gen;          /* grows with every change */
    size_t (*marks)[2];         /* the ranges changed since the save, for gen marks_gen */
    size_t nmarks;
    unsigned long marks_gen;
    int ins;                    /* the typing inserts (else it overwrites): the editor's mode */
} HexBuf;

void hex_init(HexBuf *h);
void hex_free(HexBuf *h);
/* Reads path: into memory up to limit bytes, else big. 0, or -1 with err. */
int hex_load(HexBuf *h, const char *path, size_t limit, char *err, size_t errlen);
/* Reads all of fd (stdin), at most limit bytes: 0, or -1 with err. Never big. */
int hex_load_fd(HexBuf *h, int fd, size_t limit, char *err, size_t errlen);
/* Writes the bytes to path (a temporary file renamed over it, the mode kept); returns the count,
 * or -1 with err. The undo log keeps going, the saved state is now. */
long hex_save(HexBuf *h, const char *path, char *err, size_t errlen);

size_t hex_size(const HexBuf *h);
/* The byte at off, -1 past the end (or a read error of a big file). */
int hex_get(HexBuf *h, size_t off);
/* Copies up to n bytes from off; returns how many. */
size_t hex_read(HexBuf *h, size_t off, unsigned char *out, size_t n);
/* The one primitive that changes the bytes: ndel bytes at off become the nins of ins. Recorded
 * for undo, in the open group unless hex_close closed it. -1 on a big file. */
int hex_replace(HexBuf *h, size_t off, size_t ndel, const unsigned char *ins, size_t nins);
/* The next change starts a group of its own. */
void hex_close(HexBuf *h);
/* Undoes (redoes) the last group: 1 and *off where it was, 0 if there is nothing. */
int hex_undo(HexBuf *h, size_t *off);
int hex_redo(HexBuf *h, size_t *off);
/* Different from the file as last read or saved. */
int hex_dirty(const HexBuf *h);
/* Byte off changed since the save (to show it). */
int hex_changed(HexBuf *h, size_t off);

/* The bytes a user wrote: hex digits ("de ad BE EF", "0xdeadbeef"; spaces between bytes), or a
 * text between double quotes, or (any other text) the text itself. Returns the count, at most
 * cap; *was_hex tells which reading it was. */
size_t hex_parse(const char *s, unsigned char *out, size_t cap, int *was_hex);
/* Only hex digits and blanks, an even count of digits: hex_parse would read bytes. */
int hex_is_hex(const char *s, size_t n);
/* The first occurrence of pat at or after from (back: at or before), going round the end;
 * 1 and *at, or 0. */
int hex_find(HexBuf *h, const unsigned char *pat, size_t n, size_t from, int back, size_t *at);

#endif
