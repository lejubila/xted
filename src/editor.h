#ifndef XTED_EDITOR_H
#define XTED_EDITOR_H

#include "buffer.h"
#include "doc.h"
#include "files.h"
#include "gfx.h"
#include "keymap.h"
#include "layout.h"
#include "macro.h"
#include "picker.h"
#include "recent.h"
#include "clip.h"
#include "config.h"
#include "complete.h"
#include "render.h"
#include "search.h"
#include "shell.h"
#include "tags.h"
#include "snippet.h"
#include "syntax.h"
#include "theme.h"
#include "term.h"
#include "util.h"

#include <stddef.h>
#include <stdio.h>

#define MSG_TTL_MS 5000
#define SIDEBAR_W 28

enum { PK_BUFFERS = 1, PK_FILES, PK_RESULTS, PK_COMMANDS, PK_TAGS, PK_SYMBOLS, PK_SAVECFG, PK_THEMES, PK_RECENT,
       PK_CLIPS, PK_ENCODINGS, PK_RECOVER, PK_SNIPPETS, PK_SNIPLANGS, PK_SNIPDEST,
       PK_SNIPCOPY, PK_KEYS, PK_KEYDEL, PK_MACROS, PK_AIMODELS,
       PK_CMDLIST, PK_FORMATTER, PK_SAVEDIR };

/* The editor of the shortcuts (keyedit.c): waiting for the key that replaces or joins those of a
 * command, for the answer to a question about it, or showing what each key pressed does. */
enum { KM_OFF, KM_SET, KM_ADD, KM_CONFIRM, KM_TEST };

/* Where "Salva le impostazioni" can write: a file kind, and whether the language keys go to the
 * top level (all languages) or to the section of the document's language. */
enum { DEST_USER, DEST_PROJECT, DEST_EDITORCONFIG };
typedef struct {
    int kind, lang;
} SaveDest;

/* Settings changed with a command in this session that are not tied to a document. */
/* unicode: ▸ ▾ │ ●; windows: ► ▼ in their place, the ones every Windows console font has (WGL4);
 * ascii: + - | * o */
enum { GLYPHS_UNICODE = 0, GLYPHS_WINDOWS = 1, GLYPHS_ASCII = 2 };

/* where the keys of the context go: in the message row, in a row of their own above it, nowhere */
enum { KEYBAR_MESSAGE = 0, KEYBAR_LINE = 1, KEYBAR_OFF = 2 };
/* the rows at the bottom of the screen that are not text: the message row, and the keys' own */
#define EDITOR_BOTTOM(e) ((e)->keybar == KEYBAR_LINE ? 2 : 1)

enum { PEND_THEME = 1, PEND_MOUSE = 2, PEND_GIT = 4, PEND_CLIP = 8, PEND_LANG = 16, PEND_COLORS = 32,
       PEND_GLYPHS = 64, PEND_KEYBAR = 128, PEND_NUMBERS = 256, PEND_INVIS = 512,
       PEND_SCOPE = 1024, PEND_MENUBAR = 2048, PEND_RECOVER = 4096,
       PEND_AICHAT = 8192, PEND_IMAGES = 16384, PEND_UPDATE = 32768 };

enum { FIND_OFF = 0, FIND_SEARCH, FIND_WITH, FIND_CONFIRM, FIND_FILES };

#define FIND_MAX_RESULTS 2000

/* Search and replace state (see find.c). */
typedef struct {
    int mode;               /* FIND_* */
    Matcher *m;             /* the current pattern (NULL until the first search) */
    char pat[512];          /* last accepted pattern */
    char repl[512];         /* last replacement text */
    int regex, cs, word;    /* options */
    int hl;                 /* highlight the matches of m */
    int replace;            /* the bar is for replacing */
    size_t oy, ox;          /* where the search started */
    size_t jy, jx;          /* where Ctrl+F was pressed (oy, ox move with the arrows): the jump */
    int osel;               /* the selection at that moment */
    size_t oay, oax;
    int hit_valid;
    Hit hit;                /* the match shown */
    int has_span;
    Span span;              /* replace only inside this part of the text */
    size_t sy, sx;          /* where the replacement started */
    int passed_end;
    size_t nrepl;
    int undo_open;
    FileHits files;         /* results of the last search in files */
    TagHits tags;           /* definitions offered by the last F12 */
    SymDef *defs;           /* or those of the index of the symbols (ndefs > 0) */
    size_t ndefs;
    char *tags_dir;         /* the folder of the tags file they came from */
    char tag_name[128];
} Find;


/* An extra cursor (multi-cursor mode); the primary one lives in Editor.cy/cx/sel_*. */
typedef struct {
    size_t cy, cx;
    size_t want_col;
    int sel_on;
    size_t ay, ax;
} Cursor;

/* The command running in the background and its output (see run.c). */
typedef struct {
    Doc *out;               /* the "[Output]" document, NULL until the first run */
    Job job;
    int on;                 /* a command runs (its pipe may be closed already) */
    char cmd[512];          /* the last command */
    char filter[512];       /* the last filter */
    long long t0;           /* when it started, monotonic ms */
    size_t bytes;           /* output kept so far */
    int trunc;
    int ansi;               /* inside an escape sequence we are stripping */
    size_t err_line;        /* output line of the last error visited, plus one */
} Run;

/* The AI request at work and its panes (see aicmd.c). */
typedef struct {
    Job job;
    int on;                 /* a request runs (its pipe may be closed already) */
    int chat;               /* it is a message of the chat, else a proposal */
    int stopped;            /* the user stopped it */
    char *tmp;              /* the file with the prompt, removed when it ends */
    SBuf reply;             /* the answer so far */
    long long t0;
    Doc *chatdoc;           /* "[AI]": the chat, NULL until it is opened */
    Doc *prop;              /* "[AI] proposal": the change proposed, NULL when none */
    Doc *src;               /* the document the proposal changes */
    Doc *ctx;               /* the document the chat is about */
    size_t y0, x0, y1, x1;  /* the part of src the proposal replaces */
    unsigned long gen;      /* src's text when it was asked: applied only on that */
    char *old, *neu;        /* the part as it was, and as proposed (NULL until it is complete) */
    size_t oldn, neun;
    char title[160];        /* what was asked, at the top of the proposal */
    char model[24];             /* the model of [ai] answering, "" for the command of "ai =" */
    SBuf conv;              /* the chat so far: "User: ...", "Assistant: ..." */
    char **hist;            /* the instructions and messages given, the oldest first */
    size_t nhist;
    Doc *compose;           /* "[AI] message": where a message or an instruction is written */
    int cmode;              /* what it writes: AI_COMPOSE_CHAT or AI_COMPOSE_CHANGE */
    Doc *cfrom;             /* the document it was opened from: what is written goes from there */
    size_t hidx;            /* Alt+Up/Down: the entry of hist shown, nhist for the draft */
    char *draft;            /* the text written, kept while Alt+Up shows the earlier ones */
} Ai;

enum { AI_COMPOSE_CHAT, AI_COMPOSE_CHANGE };

/* Mouse state kept between events (see mouse.c). */
typedef struct {
    long long t;            /* monotonic ms of the last press */
    int x, y, n;            /* where it was, and how many presses in a row (1..3) */
    int drag;               /* DRAG_*: what the running drag moves */
    struct Node *node;      /* the split whose border is dragged */
    size_t line0;           /* the line where a drag over the line numbers started */
} MouseState;

enum { DRAG_NONE, DRAG_TEXT, DRAG_BORDER, DRAG_SIDEBAR, DRAG_LINES };

/* The hex comparison (hexcmd.c): two hex documents, byte by byte at the same offset; the
 * differences counted for the generations ga and gb of their bytes. */
typedef struct {
    Doc *a, *b;
    size_t nranges, nbytes;
    unsigned long ga, gb;
    int counted;
} HexCmp;

typedef struct Editor {
    Doc **docs;             /* open documents, in tab order */
    size_t ndocs, docs_cap;
    Layout layout;          /* panes; the active one is shown through the fields below */
    Doc *doc;               /* document of the active pane */
    Buffer *buf;            /* &doc->buf */

    char *root;             /* folder for Ctrl+P and the browser; NULL = current folder */
    int sidebar_on;         /* file browser shown */
    int sidebar_focus;      /* keys go to the browser */
    Tree tree;
    int tree_ready;
    Picker picker;
    Find find;
    Run run;
    Ai ai;
    Keymap km;              /* which key runs which command */
    Config cfg;             /* the user's settings */
    int git_off;            /* git could not be run: the margin is off for this session */
    int mouse_on;           /* the terminal reports clicks and the wheel */
    int resize_mode;        /* the arrow keys move split borders (Alt+E) */
    MouseState mouse;
    char *cfgdir;           /* where they were read from (NULL: unknown) */
    Complete comp;          /* suggestion popup */
    SnipSession snip;       /* running snippet: Tab visits its stops */
    Cursor *xc;             /* extra cursors, in text order; see cursors.c */
    size_t nxc, xc_cap;
    int undo_hold;          /* inside cur_each: one undo group for all cursors */
    int picker_kind;        /* PK_* */
    int enc_save;           /* PK_ENCODINGS: save in the encoding chosen (else reopen in it) */
    unsigned pend;          /* PEND_*: changed since they were last saved */
    char *proj;             /* the .xted whose global settings were applied at start, or NULL */
    struct SaveDir *sdir;   /* the folders of "Save as" while Tab shows them (savebrowse.c) */
    struct CmdList *cmdl;   /* the list of Alt+R, Alt+K or "Formatter…" (cmdlist.c) */
    SaveDest *dests;        /* PK_SAVECFG: what each item of the list means */
    size_t ndests;
    FScan *fscan;           /* PK_FILES: the walk of the project, still going on (else NULL) */
    size_t *pal;            /* PK_COMMANDS: the command (table index) of each item, headings aside */
    size_t pal_last;        /* PK_COMMANDS: the command the palette was left on */
    int pal_w1, pal_w2, pal_w3;     /* PK_COMMANDS, PK_SYMBOLS: widths of the three columns */
    size_t *outline;        /* PK_SYMBOLS: line and byte of each item (pairs) */
    size_t noutline;

    /* the active pane's view, live: it is copied into the pane when focus moves */
    size_t cy, cx;          /* cursor: line, byte offset in the line */
    size_t want_col;        /* display column kept across vertical moves */
    size_t rowoff, coloff;  /* first visible line / display column */
    size_t rowsub;          /* with wrap: the first row of line rowoff that is shown */
    int rows, cols;         /* terminal size */
    int text_x, text_y;     /* top-left of the pane area (right of the sidebar, below the tab bar) */
    int menu_y, tab_y;      /* rows of the menu bar and of the tab bar, -1 when not shown */
    struct {
        int open, sel, top;     /* the open menu (menu.c): -1 for none; its chosen item and the
                                 * first one shown */
        int last;               /* the menu of the item run last: F10 opens it */
        int run[16];            /* per menu, the command run last + 1 (0: none): chosen again */
    } menu;
    int sidebar_w;          /* columns taken by the browser (0 when hidden) */
    int sidebar_cols;       /* its width when shown */
    int tabw;

    int sel_on;             /* a selection runs from the anchor to the cursor */
    size_t ay, ax;          /* selection anchor: line, byte offset */
    struct {
        Job job;
        int on;             /* the check runs */
        int manual;         /* asked with the command: say how it went */
        SBuf out;           /* what the command printed */
        long long t0;       /* when it started (mono_ms) */
        char latest[32];    /* a version newer than this one, "" if none is known */
    } upd;
    int sel_mode;           /* selection mode (Ctrl+Space): 1 characters, 2 whole lines */
    int sm_g;               /* in it, a first 'g' waits for the second */
    Doc *sm_doc;            /* the document it was started in */
    size_t sm_ay, sm_cy, sm_cx; /* line mode: anchor line and the cursor being moved */

    Clip clip;
    int clipboard_osc52;    /* also send copies to the system clipboard */
    int paste_valid;        /* the last command was a paste that Alt+V can replace */
    size_t paste_y0, paste_x0, paste_y1, paste_x1;
    size_t paste_idx;       /* kill ring entry that was pasted */

    size_t theme_idx;       /* the theme in use: e->theme differs only while one is previewed */
    size_t *theme_list;     /* PK_THEMES: the theme of each item */
    const Theme *theme;
    int color_depth;
    int colors_mode;        /* COLOR_* chosen in the palette or the configuration, -1 for auto */
    int glyphs;             /* GLYPHS_*: the symbols of the file browser, the borders, the palette */
    int keybar;             /* KEYBAR_*: where the keys of the context are shown */
    Gfx gfx;                /* the graphics protocol of the terminal, for images */
    int man_numbers, man_invis; /* Alt+G, Alt+J for every document: 0 not used, 1 on, 2 off */
    int overwrite;          /* Ins: typing goes over the characters (the cursor is underlined) */
    int unsaved_owner;      /* this xted keeps the buffers with no file (unsaved.h) */
    char *recent;           /* the file of the recent files (recent.h); NULL: not kept */
    /* the history of the jumps (Alt+Shift+Left/Right): jumps[0..njumps), the oldest first;
     * jumpi is where the cursor is in it (njumps: at none, after the last) */
    struct { Doc *doc; size_t y, x; } *jumps;
    size_t njumps, jumpi;
    int jumped;             /* the key did a jump (editor_jump_mark): its start is recorded */
    int keydepth;           /* handle_key inside handle_key (a click that is a key) */
    Recent recent_list;     /* PK_RECENT: the file of each item */
    long long unsaved_at;   /* when they are looked at again (ms) */
    struct ThemeEdit *ted;  /* the theme editor, while it is open (themeedit.h) */
    char *rec_keys;         /* PK_RECOVER: the key of each item, RECOVER_KEY bytes each */
    char sn_lang[64];       /* PK_SNIPDEST, PK_SNIPCOPY: the language of the snippets file */
    char *sn_proj;          /* PK_SNIPDEST: the document whose project it is for */
    int kmode;              /* KM_*: what the next key is for */
    int kcmd, kadd;         /* the command whose keys change; the key joins them (else replaces) */
    Key knew;               /* KM_CONFIRM: the key waiting for the answer */
    Macro mrec, mlast;      /* the keys being recorded; the macro played by Shift+F9 */
    int mrec_on;            /* recording */
    size_t mmark;           /* mrec: where the key with nothing open last started */
    const Macro *mplay;     /* being played: next_key takes its keys, from mpi */
    size_t mpi;
    int rec_done;           /* quitting: the changes were saved or discarded, no copies */
    char *unsaved_idx;      /* the index last written, to write it only when it changes */
    char hex_find[256];     /* the last search of the hex editor, as typed */
    HexCmp hcmp;            /* the files compared in hex (a NULL: none) */
    /* the image the file browser is on, shown in the active pane while it stays there */
    Doc *peek;
    char *peek_path;
    View peek_view;
    int img_px, img_py;     /* a drag in an image: where it started, the scroll then */
    long img_ix, img_iy;
    int viewer;             /* xted --view: only the preview of a file, read and left with q */
    int intro;              /* the start screen (name, version, credits) until the first key */
    const char *asking;     /* the answers of the question on the message row (ask), or NULL */
    int match_on;           /* the bracket at/before the cursor has a partner */
    size_t by, bx, my, mx;  /* that bracket and its partner */

    char hint[256];         /* "name(params)" of the call at the cursor, for the status bar */
    size_t hint_a, hint_b;  /* the current parameter inside it */
    const Doc *hint_doc;    /* where it was computed, to do it again only after a change */
    size_t hint_y, hint_x;
    unsigned long hint_gen;
    char scope[128];        /* "Class::method" the cursor is in, for the status bar */
    const Doc *scope_doc;   /* where it was computed; NULL to do it again */
    size_t scope_y;
    unsigned long scope_gen;
    size_t tree_said;       /* entry of the browser + 1 whose shortened name was last shown */

    char msg[256];
    long long msg_until;    /* monotonic ms when msg expires; 0 = sticky */
    int msg_err;            /* msg reports a failure: drawn in the colour of errors */

    int prompt_on;
    char prompt_label[64];
    char prompt_text[512];
    size_t prompt_len;
    size_t prompt_back;     /* bytes after the cursor: 0, the end, whenever the text is set */
    int prompt_browse;      /* the prompt is a path to save to: Tab shows the folders */
    char prompt_info[64];   /* shown at the right end of the prompt row */
    char *const *prompt_hist;   /* Up and Down in the prompt go through these (or NULL) */
    size_t prompt_nhist;

    int quit;
    int skip_format;        /* the next save writes the text without formatting it */
    Render *render;
} Editor;

void editor_init(Editor *e);
void editor_free(Editor *e);
/* Loads path into the buffer (before the terminal is initialised). */
int editor_open(Editor *e, const char *path, char *err, size_t errlen);
/* Reads the settings, themes and languages of the user and applies them (before the terminal
 * is started; a problem becomes the first message on screen). */
void editor_load_config(Editor *e);
/* Applies the global settings (theme, mouse, Git, clipboard) of the .xted nearest to the active
 * document, else to the current folder: after the user's file, before any command. */
void editor_load_project(Editor *e);
void editor_run(Editor *e);

/* Opens a file in the active pane (or shows it if already open). Returns the
 * document, or NULL with err. */
Doc *editor_open_doc(Editor *e, const char *path, char *err, size_t errlen);
/* Same for the contents of fd, as an unnamed document. */
Doc *editor_open_fd(Editor *e, int fd, char *err, size_t errlen);
/* Shows the file browser rooted at dir, with the keyboard focus. */
void editor_show_tree(Editor *e, const char *dir);
/* Remembers / reopens the files of the current folder (see session.h). */
void editor_save_session(Editor *e);
int editor_restore_session(Editor *e);
/* Splits the active pane (side by side if vertical). Returns 0 on success. */
int editor_split(Editor *e, int vertical);
/* Handles one key as if typed (the mouse uses it to press Enter in lists). */
void editor_key(Editor *e, Key k);
/* Shows an open document in the active pane. */
void editor_activate(Editor *e, Doc *d);
/* A read-only page of its own (a scratch document, Ctrl+W closes it) called title, with text,
 * shown in the active pane. */
Doc *editor_info_page(Editor *e, const char *title, const char *text);
/* Drops d with no question; the panes that showed it show another document. */
void editor_close_doc(Editor *e, Doc *d);
/* nd takes the place of old (the tab after it, the panes that showed it, with view v), and old
 * goes as remove_doc does (its previews too), without questions. */
void editor_swap_doc(Editor *e, Doc *old, Doc *nd, const View *v);
/* A document just read, not yet shown: its style, settings and Git marks. */
void editor_doc_ready(Editor *e, Doc *d);
/* d (just read, editor_doc_ready done) joins the documents: the last tab, shown with show (in
 * place of the empty document of the start); its recovery copy is looked for. */
void editor_add_doc(Editor *e, Doc *d, int show);
/* Moves the cursor of the active pane to a 1-based line and column. */
void editor_goto(Editor *e, size_t line, size_t col);
/* Splits the active pane giving the original pct percent; the new pane becomes active. */
int editor_split_at(Editor *e, int vertical, int pct);
/* Moves the keyboard focus to pane w. */
void editor_focus(Editor *e, Win *w);
/* Lays the panes out again (after the browser or a split border moved). */
void editor_relayout(Editor *e);
/* Re-reads the active pane's view into the live fields (after the run code edited it). */
void editor_reload_view(Editor *e);
/* One-key question on the message row: returns the lowercase key of keys, 0 on Esc. */
int editor_ask(Editor *e, const char *question, const char *keys);
/* Single-line text input on the message row (init is the starting text).
 * Returns the length, 0 if cancelled. */
size_t editor_prompt(Editor *e, const char *label, const char *init, char *out, size_t outsz);
/* A key in a text field of one line (the prompt, the search bar, the query of a list): back is
 * the bytes after the cursor; also the paste of the terminal and the key of paste. LE_* of
 * lineedit.h. */
int editor_field_key(Editor *e, char *s, size_t cap, size_t *len, size_t *back, Key k);
/* Display column of a cursor of any pane. */
size_t editor_view_col(const Buffer *b, const View *v, int tabw);
/* Makes the live view and the pane's copy agree. */
void editor_store_view(Editor *e);

/* Shows a message on the last row; ttl_ms == 0 keeps it until replaced. */
void editor_set_msg(Editor *e, long ttl_ms, const char *fmt, ...) XTED_PRINTF(3, 4);
void editor_set_err(Editor *e, long ttl_ms, const char *fmt, ...) XTED_PRINTF(3, 4);
/* Display column of the cursor within its line. */
size_t editor_cursor_col(const Editor *e);
/* The cell at row, col of pane w's text (seen through v): its line and byte; 0 when the text
 * ends above it (the last line then). */
int editor_cell(const Win *w, const View *v, size_t row, size_t col, size_t *y, size_t *x);
/* Where byte x of line y is drawn in pane w: row and column of its text; 0 if not shown. */
int editor_screen_at(const Win *w, const View *v, size_t y, size_t x, size_t *row, size_t *col);

/* Commands that live in editor.c, available to the palette (see commands.c). */
void editor_cmd_save(Editor *e);
void editor_cmd_save_as(Editor *e);
void editor_cmd_save_all(Editor *e);
void editor_cmd_open(Editor *e);
void editor_cmd_new_file(Editor *e);
void editor_cmd_quick_open(Editor *e);
void editor_cmd_buffers(Editor *e);
void editor_cmd_symbols(Editor *e);
void editor_cmd_close_buffer(Editor *e);
void editor_cmd_quit(Editor *e);
void editor_cmd_next_buffer(Editor *e);
void editor_cmd_prev_buffer(Editor *e);
void editor_cmd_buffer_1(Editor *e);
void editor_cmd_buffer_2(Editor *e);
void editor_cmd_buffer_3(Editor *e);
void editor_cmd_buffer_4(Editor *e);
void editor_cmd_buffer_5(Editor *e);
void editor_cmd_buffer_6(Editor *e);
void editor_cmd_buffer_7(Editor *e);
void editor_cmd_buffer_8(Editor *e);
void editor_cmd_buffer_last(Editor *e);
void editor_cmd_split_v(Editor *e);
void editor_cmd_split_h(Editor *e);
void editor_cmd_close_win(Editor *e);
void editor_cmd_next_win(Editor *e);
void editor_cmd_prev_win(Editor *e);
void editor_cmd_toggle_tree(Editor *e);
void editor_cmd_match(Editor *e);
/* Ctrl+Home, Ctrl+End: commands, so that a terminal that does not tell them from Home and End
 * (PuTTY) can have other keys in [keys]; with Shift they stay movements that select. */
void editor_cmd_file_start(Editor *e);
void editor_cmd_file_end(Editor *e);
/* Shift+Home, Shift+End as commands, for the same reason; Home is the smart one. */
void editor_cmd_line_start(Editor *e);
void editor_cmd_line_end(Editor *e);
void editor_cmd_select_home(Editor *e);
void editor_cmd_select_end(Editor *e);
/* The clipboard history (PK_CLIPS): the entries of the kill ring, newest first. */
/* The list of the encodings (PK_ENCODINGS): reopen the file reading it in the one chosen, or
 * save it in it (also a click on the encoding in the status bar). */
void editor_cmd_reopen_encoding(Editor *e);
void editor_cmd_save_encoding(Editor *e);
void editor_cmd_clip_history(Editor *e);
void editor_cmd_clip_clear(Editor *e);
void editor_cmd_theme(Editor *e);
void editor_cmd_colors(Editor *e);
void editor_cmd_glyphs(Editor *e);
void editor_cmd_keybar(Editor *e);
void editor_cmd_images(Editor *e);
/* The value of "images" for the palette: "auto (sixel)"… */
void editor_images_label(const Editor *e, char *out, size_t n);
/* From prepare_frame: asks the terminal about images when one is shown for the first time,
 * and sets the pixels of a cell for the image panes. */
void editor_gfx_frame(Editor *e);
/* From next_key: an answer of the terminal (KEY_REPLY). */
void editor_gfx_reply(Editor *e, const char *s, size_t n);
/* xted --cat: asks the terminal and waits for the answer. */
void editor_gfx_sync(Editor *e);
void editor_cmd_about(Editor *e);
void editor_cmd_json_check(Editor *e);
void editor_cmd_md_preview(Editor *e);
/* xted --view: the active pane shows the Markdown preview of src, and the editor becomes a
 * viewer (Editor.viewer). */
void editor_md_viewer(Editor *e, Doc *src);
/* xted --cat: the Markdown preview of src, width columns wide, appended to out (styled: with
 * the colours and attributes of render_md_print). */
void editor_md_print(Editor *e, const Buffer *src, int width, int styled, SBuf *out);
/* xted --cat and --view: arg ("-": stdin) as a read-only document, not yet shown, in the
 * language called lang ("text": none) or the one it looks like (stdin with no sign of one:
 * Markdown); NULL with err if it cannot be read or lang is no language. */
Doc *editor_view_load(Editor *e, const char *arg, const char *lang, char *err, size_t n);
/* Is d shown rendered (Markdown with no lang given) rather than as a coloured source? */
int editor_view_md(const Doc *d, const char *lang);
/* d printed for --cat: rendered as Markdown (width columns) or as a source. */
void editor_view_print(Editor *e, Doc *d, const char *lang, int width, int styled, SBuf *out);
/* d, from editor_view_load, becomes the only thing shown, as a viewer (Editor.viewer). */
void editor_viewer(Editor *e, Doc *d, const char *lang);
void editor_cmd_git_blame(Editor *e);
void editor_cmd_git_diff(Editor *e);
/* Enter in a comparison with HEAD: goes to the line of the file. Returns 0 elsewhere. */
int editor_diff_enter(Editor *e);
/* What is done before a frame is drawn (layout, scroll, previews made again): for the tests. */
void editor_render_prepare(Editor *e);
void editor_cmd_json_format(Editor *e);
void editor_cmd_json_compact(Editor *e);
/* "unicode", "windows" or "ascii". */
const char *editor_glyphs_name(int g);
const char *editor_keybar_name(int k);
/* The colour mode for the palette: "auto (256)", "truecolor", "256", "16", "none". */
void editor_colors_label(const Editor *e, char *out, size_t n);
void editor_cmd_indent_tabs(Editor *e);
void editor_cmd_indent_spaces2(Editor *e);
void editor_cmd_indent_spaces4(Editor *e);
void editor_cmd_indent_spaces8(Editor *e);
void editor_cmd_indent_to_tabs(Editor *e);
void editor_cmd_indent_to_spaces(Editor *e);
void editor_cmd_indent_detect(Editor *e);
void editor_cmd_redraw(Editor *e);
void editor_cmd_git(Editor *e);
void editor_cmd_toggle_mouse(Editor *e);
void editor_cmd_toggle_autosuggest(Editor *e);
void editor_cmd_toggle_autopair(Editor *e);
void editor_cmd_toggle_numbers(Editor *e);
void editor_cmd_toggle_overwrite(Editor *e);
void editor_cmd_select_mode(Editor *e);
/* The buffers with no file kept between sessions (keep_unsaved): takes them when no other xted
 * does, and opens them; then writes what changed (force: now, as at exit). */
void editor_unsaved_start(Editor *e);
/* From now on the files opened, saved under a name and closed go to the list of the recent
 * files (recent_files, Alt+P), with those already open. */
void editor_recent_start(Editor *e);
void editor_cmd_recent(Editor *e);
/* The command of this key is a jump (to a symbol, a line, a result, an error…): where the
 * cursor was before goes to the history of the jumps. A change of document is one anyway. */
void editor_jump_mark(Editor *e);
/* A jump from (y, x) of the active document: the start of a search ended elsewhere. */
void editor_jump_from(Editor *e, size_t y, size_t x);
void editor_cmd_jump_back(Editor *e);
void editor_cmd_jump_forward(Editor *e);
/* Also the copies of the files changed and not saved (recover), each written again when its text
 * changed and the time since the last one is enough. */
void editor_unsaved_sync(Editor *e, int force);
/* The copies of the files changed and not saved (recover.h): the orphan copies at the start
 * (said in a message), the question for the document shown when it has one (from the loop of
 * editor_run, when no list or prompt waits), the list of them and the setting. */
void editor_recover_start(Editor *e);
void editor_recover_offer(Editor *e);
void editor_cmd_recover_files(Editor *e);
void editor_cmd_toggle_recover(Editor *e);
/* The theme editor (themeedit.c): opened by the command; while open it takes the keys and the
 * clicks (editor_ted_key, editor_ted_mouse), editor_ted_frame shows a colour being typed;
 * editor_ted_save writes the theme as name in the user's themes and puts it in use. */
void editor_cmd_theme_edit(Editor *e);
/* Snippets (snipedit.c): the list to insert one, the files to edit (a list of languages, then of
 * user and project), one from the selection, a built-in one copied into the user's file. */
void editor_cmd_snippet_insert(Editor *e);
void editor_cmd_snippet_edit(Editor *e);
void editor_cmd_snippet_from_selection(Editor *e);
void editor_cmd_snippet_copy(Editor *e);
/* Enter on item idx of a list of the snippets (kind PK_SNIP*). */
void editor_snip_pick(Editor *e, int kind, size_t idx);
/* After d was saved: a .snippets file is checked, the first error said. */
void editor_snip_saved(Editor *e, const struct Doc *d);
/* The shortcuts (keyedit.c): the list of the commands with their keys (PK_KEYS). */
void editor_cmd_keys(Editor *e);
/* A key in that list (or in PK_KEYDEL): 1 if it was used. */
int editor_keys_list_key(Editor *e, Key k);
/* After the query of the list changed: a key typed brings its command first. */
void editor_keys_typed(Editor *e);
/* Keyboard macros (macrocmd.c). */
void editor_cmd_macro_record(Editor *e);
void editor_cmd_macro_play(Editor *e);
void editor_cmd_macro_repeat(Editor *e);
void editor_cmd_macro_lines(Editor *e);
void editor_cmd_macro_save(Editor *e);
void editor_cmd_macro_list(Editor *e);
/* Plays the last macro times times (0: as long as it takes the cursor to a later line), as one
 * undo step. Returns the runs. */
size_t editor_macro_play_times(Editor *e, size_t times);
/* The next key of the macro being played, in *k: 1, else 0 (from the terminal). */
int editor_macro_next(Editor *e, Key *k);
/* A key that came from the terminal: recorded while recording. */
void editor_macro_note(Editor *e, Key k);
/* Before a key is handled at the top: where a key with nothing open starts. */
void editor_macro_mark(Editor *e);
/* Enter on item idx of PK_MACROS; Canc there. */
void editor_macro_pick(Editor *e, size_t idx);
int editor_macro_list_key(Editor *e, Key k);
/* The AI (aicmd.c): the commands, the hooks of the event loop (as run.h's), the keys of its
 * panes (Enter, Esc: 1 if used), a document going away, the end of the editor. */
void editor_cmd_ai_ask(Editor *e);
void editor_cmd_ai_chat(Editor *e);
void editor_cmd_ai_explain(Editor *e);
void editor_cmd_ai_document(Editor *e);
void editor_cmd_ai_fix(Editor *e);
void editor_cmd_ai_new_chat(Editor *e);
void editor_cmd_ai_stop(Editor *e);
/* The list of the AI models ([ai] of the configuration): Enter uses one, Ins adds, Ctrl+E changes
 * the command, Del removes; the key of the list (1 if used). */
void editor_cmd_ai_model(Editor *e);
void editor_cmd_ai_chat_side(Editor *e);
int editor_ai_chat_shown(const Editor *e);   /* a pane shows the AI chat */

/* ---- the hex editor (hexcmd.c): a document with Doc.hex ---------------------------------- */
/* Alt+Shift+H: the active file as bytes, or back as text (asking to save first). */
void editor_cmd_hex(Editor *e);
/* d (with a file, not modified) as bytes (hex) or as text, in its place, the cursor near where
 * it was: the new document, or NULL with a message. */
Doc *editor_hex_switch(Editor *e, Doc *d, int hex);
/* «Compare with…»: the active file and another one, side by side in hex. */
void editor_cmd_hex_compare(Editor *e);
/* a and b (hex documents) compared, in two panes side by side; 0, or -1 with a message. */
int editor_hex_compare(Editor *e, Doc *a, Doc *b);
/* «List of the differences»: the ranges that differ, in a pane below; Enter goes to one. */
void editor_cmd_hex_compare_list(Editor *e);
/* Enter in that list: 1 when it was one. */
int editor_hex_list_enter(Editor *e);
/* d goes: the comparison it was in ends. */
void editor_hex_forget(Editor *e, const Doc *d);
/* From prepare_frame: the panes of a comparison follow the active one, the count is redone. */
void editor_hex_frame(Editor *e);
/* The byte at off of d differs from the other file of the comparison. */
int editor_hex_differs(const Editor *e, const Doc *d, size_t off);
/* The document of path as bytes: the one open (a text without changes goes to hex), or read
 * (shown with show). NULL with err. */
Doc *editor_hex_open(Editor *e, const char *path, int show, char *err, size_t n);
/* d as xxd/hexdump -C do, on f; colours with styled. */
void editor_hex_print(const Editor *e, Doc *d, int styled, FILE *f);
/* arg ("-": stdin) read as bytes for xted --view --hex: a read-only document, not shown yet. */
Doc *editor_hex_load(Editor *e, const char *arg, char *err, size_t n);
/* xted --view of a hex document: the keys that read (1: taken). */
int editor_hex_viewer_key(Editor *e, Key k);

/* An image in a pane (imgcmd.c): num/den screen pixels for a pixel of the image, which is
 * dw x dh of them with its top left at (ox, oy) of the W x H2 pixels of the pane; a cell is
 * cw x ch screen pixels (1 x 2 with half blocks, the real ones with a graphics protocol). */
typedef struct {
    long num, den, dw, dh, ox, oy, W, H2;
    int cw, ch;
} ImgGeom;

/* The pixels of a cell for every image pane: 1 when they changed. */
int editor_img_units(int cw, int ch);

void editor_img_geom(const Win *w, const Doc *d, const View *v, ImgGeom *g);
/* The color of pixel (X, Y) of the pane, on the checkerboard or the background when it is not
 * opaque: 0 when it is outside the image. */
int editor_img_pixel(const Editor *e, const Doc *d, const ImgGeom *g, long X, long Y, Rgb *c);
/* From prepare_frame: the image shrunk for its zoom, the scroll kept inside it. */
void editor_img_prepare(const Win *w, Doc *d, View *v);
void editor_img_status(const Win *w, const Doc *d, const View *v, char *out, size_t n);
/* The keys of the image view (1: taken); the commands of editor_img_cmd_on pass. */
int editor_img_key(Editor *e, Key k);
int editor_img_viewer_key(Editor *e, Key k);
int editor_img_cmd_on(int idx);
void editor_img_wheel(Win *w, int n);
void editor_img_press(Editor *e, Win *w, int x, int y);
void editor_img_drag(Editor *e, int x, int y);
/* From prepare_frame: the image the file browser is on, as Editor.peek. */
void editor_img_peek(Editor *e);
/* The preview of path, given to the caller (NULL when it is not that one). */
Doc *editor_img_take_peek(Editor *e, const char *path);
/* xted --cat of an image: half blocks at most width wide (styled), or the bytes of the file. */
void editor_img_print(const Editor *e, Doc *d, int width, int styled, SBuf *out);
/* The keys of a hex document (before the text's): 1 if taken. A command that has no meaning
 * there is refused with a message; those of editor_hex_cmd_ok go on as usual. */
int editor_hex_key(Editor *e, Key k);
/* Command idx works in a hex document as it is (files, panes, settings...). */
int editor_hex_cmd_ok(int idx);
/* Command idx has a hex version or works as it is: the menu shows the others grey. */
int editor_hex_cmd_on(int idx);
/* From save_doc_as: the bytes to the file (target: a new name), with the message. */
int editor_hex_save(Editor *e, Doc *d, const char *target);
/* The first row shown follows the cursor (active) and stays inside the bytes. */
void editor_hex_scroll(Win *w, int active);
/* Geometry of the rows of w: bytes per row, digits of the offset, the column (in the text area)
 * of byte i of a row in the hex or in the text part. */
int editor_hex_per_row(const Win *w);
int editor_hex_offw(const Doc *d);
int editor_hex_x(const Win *w, int i, int ascii);
/* The byte at column x (in the text area) of row y of w: 1, the offset, which part. */
int editor_hex_cell(const Win *w, int x, int y, size_t *off, int *ascii);
/* The right part of the status line of a hex pane, within width columns. */
void editor_hex_status(const Editor *e, const Doc *d, const View *v, char *out, size_t n,
                       size_t width);
/* The mouse in a hex pane: the wheel (n rows), a press (shift: extends) and a drag at a cell of
 * the screen. */
void editor_hex_wheel(Win *w, int n);
void editor_hex_press(Editor *e, Win *w, int x, int y, int shift);
void editor_hex_drag(Editor *e, int x, int y);
int editor_ai_models_key(Editor *e, Key k);
/* A change asked with instr (shown as title), as F2 does after its prompt. */
void editor_ai_change(Editor *e, const char *instr, const char *title);
/* A message of the chat, about the active document (and its selection). */
void editor_ai_send(Editor *e, const char *msg);
/* The proposal complete: applies it (1) or not (0, with a message). */
int editor_ai_apply(Editor *e);
/* The check for a new version (updcmd.c): at start, once a day; the loop of next_key waits
 * editor_update_timeout ms (-1: nothing runs) and then calls editor_update_pump. */
void editor_update_start(Editor *e);
int editor_update_timeout(const Editor *e);
void editor_update_pump(Editor *e);
void editor_cmd_check_updates(Editor *e);
void editor_cmd_toggle_update_check(Editor *e);
int ai_fd(const Editor *e);
int ai_timeout(const Editor *e);
void ai_pump(Editor *e);
int ai_key(Editor *e, Key k);
void ai_doc_removed(Editor *e, Doc *d);
void ai_shutdown(Editor *e);
/* The AI chat of a session again: its text, the conversation, the file it is about (or NULL),
 * the message not sent yet. */
void editor_ai_restore(Editor *e, Doc *ctx, const char *conv, size_t convlen, const char *text,
                       size_t textlen, const char *draft, size_t draftlen);
void ai_free(Editor *e);
/* The next key, from a macro being played or the terminal (drawing the screen while waiting).
 * Returns -1 at the end of the input. */
int editor_next_key(Editor *e, Key *k);
/* A key while e->kmode is on (capture, question, test): 1 if it was used. */
int editor_keys_mode(Editor *e, Key k);
int editor_ted_key(Editor *e, Key k);
void editor_ted_mouse(Editor *e, const MouseEv *ev);
void editor_ted_frame(Editor *e);
int editor_ted_save(Editor *e, const char *name, char *err, size_t errlen);
void editor_ted_free(Editor *e);
void editor_cmd_toggle_invisibles(Editor *e);
void editor_cmd_toggle_git(Editor *e);
void editor_cmd_toggle_scope(Editor *e);
void editor_cmd_toggle_menubar(Editor *e);
void editor_cmd_menu(Editor *e);
void editor_cmd_toggle_wrap(Editor *e);
void editor_cmd_format(Editor *e);
/* cmdlist.c: the commands kept for Alt+R and Alt+K, the formatters of a language */
void editor_cmd_run_list(Editor *e);
void editor_cmd_filter_list(Editor *e);
void editor_cmd_formatter(Editor *e);
/* "Formatter…" when Alt+Shift+F finds none: the document is formatted once one is chosen. */
void editor_formatter_ask(Editor *e);
int editor_cmdlist_key(Editor *e, Key k);
void editor_cmdlist_free(Editor *e);

/* savebrowse.c: the folders of "Save as". editor_save_browse lists the folder of path (Tab in
 * the prompt) until one is chosen: then path is the file to save to and it returns 1. */
int editor_save_browse(Editor *e, char *path, size_t cap);
int editor_savedir_key(Editor *e, Key k);
int editor_savedir_is_file(const Editor *e, size_t item);
/* The settings of d computed again (after a command changed one of its own). */
void editor_apply_cfg(Editor *e, Doc *d);
void editor_cmd_save_no_format(Editor *e);
void editor_cmd_toggle_clipboard(Editor *e);
void editor_cmd_language(Editor *e);
/* F1: the help page, a read-only document "[Help]" made from the commands and their keys. */
void editor_cmd_help(Editor *e);
void editor_cmd_save_settings(Editor *e);
void editor_cmd_resize_mode(Editor *e);
void editor_cmd_equalize(Editor *e);
/* Alt+X: the list of all commands. */
void editor_cmd_palette(Editor *e);

#endif
