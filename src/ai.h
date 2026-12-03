#ifndef XTED_AI_H
#define XTED_AI_H

#include "buffer.h"
#include "util.h"

#include <stddef.h>

/* The text given to the AI command (the "ai =" program of the configuration, which reads it on
 * stdin and writes the answer on stdout) and what is made of its answer; no terminal. */

/* The lines of the document sent at most (around the part), and their bytes at most. */
#define AI_CONTEXT_LINES 2000
#define AI_FILE_MAX (256u << 10)

typedef struct {
    const char *instr;      /* what the user asks */
    const char *name;       /* the file name, "" for none */
    const char *lang;       /* the language of the document, "" for none */
    const char *ui;         /* the language of the interface, as "Italiano" */
    const char *text;       /* the whole document */
    size_t n;
    const char *part;       /* the part to change or talk about (NULL: none) */
    size_t pn;
    size_t y0, y1;          /* its lines (0-based, both included) */
    size_t ctx;             /* lines of the document sent at most */
    const char *conv;       /* the chat: the conversation so far, NULL for a change */
} AiReq;

/* The prompt of a request. A change asks for the new text of the part in a code block; a chat
 * message (conv not NULL) is the last "User:" turn after the conversation. */
void ai_prompt(const AiReq *r, SBuf *out);

/* The code of an answer: the inside of its first ``` block (also one still open), or else the
 * whole answer without the blank lines around it. Returns a malloc'ed text and its length. */
char *ai_code(const char *s, size_t n, size_t *len);

/* The differences of the lines of b from a, one line each: " " same, "-" only in a, "+" only
 * in b. */
void ai_diff(const char *a, size_t an, const char *b, size_t bn, SBuf *out);

/* The ``` block around line y of b: its lines from *y0 up to *y1 excluded. Returns 0 when y is
 * in no block. */
int ai_block_at(const Buffer *b, size_t y, size_t *y0, size_t *y1);

#endif
