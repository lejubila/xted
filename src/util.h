#ifndef XTED_UTIL_H
#define XTED_UTIL_H

#include <stddef.h>

#ifdef __GNUC__
#define XTED_PRINTF(a, b) __attribute__((format(printf, a, b)))
#else
#define XTED_PRINTF(a, b)
#endif

void die(const char *fmt, ...) XTED_PRINTF(1, 2);
void *xmalloc(size_t n);
void *xrealloc(void *p, size_t n);
char *xstrdup(const char *s);
/* NUL-terminated copy of the first n bytes, trailing blanks dropped. */
char *xstrndup(const char *s, size_t n);
/* base + "/xted" (malloc'ed). The folder used to be called "ked": if only that one exists, it
 * is the one returned, so that configuration and sessions made before the rename stay in use. */
char *app_dir(const char *base);
/* Monotonic clock in milliseconds and microseconds: long long, as a 32-bit long overflows
 * (in microseconds after 36 minutes of uptime). */
long long mono_ms(void);
long long mono_us(void);

/* Growable byte string. Not NUL-terminated. */
typedef struct {
    char *p;
    size_t len, cap;
} SBuf;

#define SBUF_INIT { NULL, 0, 0 }

void sbuf_free(SBuf *b);
/* Returns the bytes and leaves b empty; the caller frees them. */
char *sbuf_steal(SBuf *b);
void sbuf_reserve(SBuf *b, size_t extra);
void sbuf_add(SBuf *b, const char *s, size_t n);
void sbuf_adds(SBuf *b, const char *s);
void sbuf_addf(SBuf *b, const char *fmt, ...) XTED_PRINTF(2, 3);

#endif
