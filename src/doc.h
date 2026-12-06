#ifndef XTED_DOC_H
#define XTED_DOC_H

#include "buffer.h"
#include "recover.h"
#include "syntax.h"

#include <stddef.h>
#include <sys/stat.h>
#include <sys/types.h>

/* Where a window is looking at a document: cursor, scroll and selection. */
typedef struct {
    size_t cy, cx;
    size_t want_col;
    size_t rowoff, coloff;
    size_t rowsub;          /* with wrap: the first row of line rowoff that is shown */
    int sel_on;
    size_t ay, ax;
    /* a hex document (Doc.hex): the byte of the cursor, the other end of the selection (with
     * hsel), the first row shown; the cursor in the text column, on the second digit */
    size_t hoff, hanchor, htop;
    int hsel, hascii, hlow;
    /* an image (Doc.img): the zoom in thousandths (0: as large as the pane), the first pixel
     * shown at the left and at the top when it is larger than the pane */
    int izoom;
    long ix, iy;
} View;

/* An indentation style found in the file or chosen with a command. */
typedef struct {
    int set;                /* the fields below mean something */
    int expand;             /* spaces rather than tab characters */
    int width;              /* spaces of a level (when expand) */
    int tabw;               /* tab width to draw, 0: not decided */
} IndentStyle;

/* An open file: its text, language and what we know about it on disk. */
typedef struct Doc {
    Buffer buf;
    Syntax *syn;            /* NULL: plain text */
    int readonly;           /* the file exists and is not writable */
    int gutter;             /* a margin column shows the Git marks of Line.git */
    int tabw;               /* tab width, from the configuration for this language */
    int expand_tab;         /* Tab inserts spaces */
    int indent_w;           /* spaces of one indentation level (with expand_tab, else tabw) */
    IndentStyle det;        /* the style the text itself has (indent_detect) */
    IndentStyle man;        /* chosen by the user with a command: wins over everything */
    int trim_space;         /* strip trailing blanks on save */
    int final_nl;           /* always end the file with a newline on save */
    int autosuggest;
    int autopair;
    int suggest_min;
    int man_sug, man_pair;  /* switched with a command: 0 not, 1 on, 2 off (wins over the files) */
    int numbers;            /* the line numbers in the margin (never in a scratch document) */
    unsigned unsaved_id;    /* no file: its number in the folder of the unsaved buffers, 0 none */
    unsigned long unsaved_gen;  /* Buffer.gen when its text was last written there */
    char rec_key[RECOVER_KEY];  /* recover.h: the key of its file ("" none), rec_path the path */
    char *rec_path;
    int rec_state;          /* REC_* (editor.c): an orphan copy of the file, another xted */
    int rec_copy;           /* a copy of its changes is on disk, with Buffer.gen rec_gen */
    unsigned long rec_gen;
    long long rec_at;       /* no new copy before this time (ms) */
    int invisibles;         /* line ends, tabs and trailing spaces drawn */
    int wrap;               /* long lines go on in the rows below (never in a scratch document) */
    int man_wrap;           /* switched with a command: 0 not, 1 on, 2 off */
    char man_format[256];   /* chosen with "Formatter…" (wins over the files), "" when not */
    char format[256];       /* the "format" of its language: "", "off", "auto" or a command */
    char *title;            /* name shown instead of a file name (scratch documents) */
    int scratch;            /* not a file: never saved, kept out of sessions and exit checks */
    int disk_known;         /* mtime/size/ino describe the file as we read or wrote it */
    int enc_force;          /* ENC_*: the encoding chosen to read the file in; ENC_AUTO: none */
    struct timespec mtime;
    off_t size;
    ino_t ino;
    View last;              /* where the cursor was when the document was last left */
    struct MdPreview *md;   /* a Markdown preview: its source and the style of its text */
    struct Doc *diff_src;   /* a comparison with HEAD (editor_cmd_git_diff): of this document */
    int hexlist;            /* the list of the differences of the hex comparison (Editor.hcmp) */
    struct ImgDoc *img;     /* an image, shown as such (imgcmd.c); buf is empty, with the name */
    struct HexBuf *hex;     /* the bytes of the file, shown by the hex editor (hexcmd.c); buf is
                             * then empty, with the name and the modified flag */
} Doc;

Doc *doc_new(void);
void doc_free(Doc *d);
/* Replaces the language (takes ownership of syn, which may be NULL). */
void doc_set_syntax(Doc *d, Syntax *syn);

/* Loads a file into a new document (0 on success, -1 with err). A nonexistent
 * path gives an empty new document. The encoding: enc_force, else the BOM, else the charset of
 * .editorconfig, else what the bytes look like. */
int doc_load(Doc *d, const char *path, char *err, size_t errlen);
/* Loads from an open descriptor (stdin); the document has no name. */
int doc_load_fd(Doc *d, int fd, char *err, size_t errlen);
/* Saves (to path, or to the document's own name if NULL) and records the
 * new state on disk. Returns bytes written, or -1 with err. */
long doc_save(Doc *d, const char *path, char *err, size_t errlen);

enum { DISK_SAME = 0, DISK_CHANGED = 1, DISK_MISSING = 2 };
/* Has the file changed since we read or wrote it? */
int doc_disk_changed(const Doc *d);
/* Takes the file's current state on disk as the one we know. */
void doc_accept_disk(Doc *d);
/* Reads path as bytes for the hex editor (Doc.hex, made if missing; beyond limit bytes the file
 * is read a window at a time and is read-only). 0, or -1 with err. */
int doc_load_hex(Doc *d, const char *path, size_t limit, char *err, size_t errlen);
/* Reads path as an image (Doc.img, read-only). 0, or -1 with err. */
int doc_load_image(Doc *d, const char *path, char *err, size_t errlen);
/* Re-reads the file, dropping undo history. */
int doc_reload(Doc *d, char *err, size_t errlen);

/* Short name for a tab: the file name, or "[Senza nome]". */
const char *doc_base_name(const Doc *d);

#endif
