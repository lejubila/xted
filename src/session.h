#ifndef XTED_SESSION_H
#define XTED_SESSION_H

#include <stddef.h>

/* Files that were open in a folder and where the cursor was in each. */
typedef struct {
    char *path;             /* absolute */
    size_t y, x, rowoff;
    int hex;                /* shown in hex, at byte hoff with row htop on top */
    size_t hoff, htop;
} SessionEntry;

typedef struct {
    SessionEntry *e;
    size_t n, cap;
    size_t active;          /* index of the file that was shown */
    char *layout;           /* panes, as written by the editor (NULL: none) */
    size_t activewin;       /* which pane had the focus, in reading order */
    int sidebar;            /* the file browser was shown */
    int chat;               /* a pane showed the AI chat: the fields below hold it */
    long chat_ctx;          /* entry of the file the chat is about, -1 none */
    char *conv, *chat_text; /* the conversation sent to the AI, the text of the pane */
    size_t convlen, chat_textlen;
    char *draft;            /* a message written and not sent yet */
    size_t draftlen;
} Session;

/* File that holds the session of the current folder, under $XDG_STATE_HOME
 * (or ~/.local/state)/xted/sessions/. malloc'ed; NULL if there is no home. */
char *session_file(void);
void session_add(Session *s, const char *path, size_t y, size_t x, size_t rowoff);
/* Keeps a copy of the AI chat (conversation, text of its pane, message not sent) in the session. */
void session_set_chat(Session *s, long ctx, const char *conv, size_t convlen, const char *text,
                      size_t textlen, const char *draft, size_t draftlen);
/* Writes (creating folders) or, with no entries, removes the file. 0 on success. */
int session_save(const char *file, const Session *s);
/* 0 on success; -1 if the file is missing or malformed. */
int session_load(const char *file, Session *s);
void session_free(Session *s);

#endif
