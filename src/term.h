#ifndef XTED_TERM_H
#define XTED_TERM_H

#include <stddef.h>
#include <stdint.h>

enum { MOD_SHIFT = 1, MOD_ALT = 2, MOD_CTRL = 4 };

/* Key codes below 0x110000 are Unicode code points (control characters
 * included, e.g. Ctrl+S is 0x13); special keys live above KEY_SPECIAL. */
enum {
    KEY_NONE = 0,
    KEY_TAB = 9,
    KEY_ENTER = 13,
    KEY_ESC = 27,
    KEY_BACKSPACE = 127,
    KEY_SPECIAL = 0x200000,
    KEY_UP, KEY_DOWN, KEY_LEFT, KEY_RIGHT,
    KEY_HOME, KEY_END, KEY_PGUP, KEY_PGDN,
    KEY_DEL, KEY_INS,
    KEY_FOCUS_IN, KEY_FOCUS_OUT,    /* the terminal window gained / lost focus */
    KEY_F1, KEY_F2, KEY_F3, KEY_F4, KEY_F5, KEY_F6,
    KEY_F7, KEY_F8, KEY_F9, KEY_F10, KEY_F11, KEY_F12,
    KEY_PASTE,      /* bracketed paste: the text is in term_paste_text() */
    KEY_MOUSE,      /* a mouse event: see term_mouse_event() */
    KEY_EOF,
    KEY_CMD,        /* a button of the message row for a command with no key: its index in mods */
    KEY_REPLY       /* the terminal answering a question (term_reply_text): not a key */
};

#define CTRL(c) ((c) & 0x1f)

typedef struct {
    uint32_t code;
    int mods;
} Key;

typedef enum { MOUSE_PRESS, MOUSE_RELEASE, MOUSE_DRAG, MOUSE_WHEEL_UP, MOUSE_WHEEL_DOWN } MouseKind;

typedef struct {
    MouseKind kind;
    int button;         /* 0 left, 1 middle, 2 right (not meaningful for the wheel) */
    int x, y;           /* 0-based cell */
    int mods;           /* MOD_* */
} MouseEv;

enum { TERM_EV_KEY = 1, TERM_EV_RESIZE = 2, TERM_EV_FD = 4, TERM_EV_SERVER = 8 };

/* Raw mode + alternate screen; the terminal is restored on exit, on fatal
 * signals and on SIGTERM/SIGHUP. Returns -1 if stdin/stdout is not a tty. */
int term_init(void);
/* Async-signal-safe and idempotent. */
void term_restore(void);
void term_size(int *rows, int *cols);
/* Before styled text goes to a terminal on stdout without term_init (xted --cat): on Windows the
 * console gets VT sequences and UTF-8 until the end. -1 if it cannot have them. */
int term_print_init(void);

/* Blocks until input or a resize arrives (timeout_ms < 0: no timeout).
 * Returns a mask of TERM_EV_*, 0 on timeout. */
int term_wait(int timeout_ms);
int term_has_input(void);
/* Also wakes term_wait when fd is readable (TERM_EV_FD); -1 stops watching. One at a time. */
void term_watch(int fd);
/* Also wakes term_wait when the channel of ipc.h has a client (TERM_EV_SERVER): a descriptor, a
 * HANDLE (an event) on Windows; -1 for none. */
void term_watch_server(intptr_t h);
/* Reads one key from the buffered input; code is KEY_NONE for sequences
 * that are ignored, KEY_EOF when stdin is closed. */
void term_read_key(Key *k);
/* Text of the last KEY_PASTE; valid until the next one. Never NULL. */
const char *term_paste_text(size_t *n);
/* Sets that text (a paste played back from a macro). */
void term_paste_set(const char *s, size_t n);
/* The bytes of the last KEY_REPLY: a device attributes report (ESC [ ? … c), a size in pixels
 * (ESC [ 4/6 ; h ; w t) or an APC string (ESC _ … ESC \\). */
const char *term_reply_text(size_t *n);
/* The size of a cell in pixels from the system, when it knows it: 0, or -1. */
int term_cell_px(int *cw, int *ch);
/* Without term_init (xted --cat): writes q to the terminal and collects what it answers until
 * a device attributes report (ESC [ ? … c), at most timeout_ms; the bytes in out (NUL-ended),
 * their number, or -1 when there is no terminal to ask. */
int term_query(const char *q, char *out, size_t n, int timeout_ms);
/* Reports clicks, drags and the wheel (xterm SGR protocol) as KEY_MOUSE; off by default. */
void term_mouse(int on);
/* The event of the last KEY_MOUSE. */
MouseEv term_mouse_event(void);
void term_write(const char *s, size_t n);

#endif
