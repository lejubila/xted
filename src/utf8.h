#ifndef XTED_UTF8_H
#define XTED_UTF8_H

#include <stddef.h>
#include <stdint.h>

/* Decodes one code point from s (len > 0). Always consumes >= 1 byte; an
 * invalid sequence yields U+FFFD and consumes a single byte. */
int utf8_decode(const char *s, size_t len, uint32_t *cp);
/* Encodes cp into out (>= 4 bytes); returns the byte count. */
int utf8_encode(uint32_t cp, char *out);

int cp_is_combining(uint32_t cp);
/* Part of a word: ASCII letters, digits, '_' and any non-ASCII character. */
int cp_is_word(uint32_t cp);
/* Upper and lower case of Latin (ASCII, Latin-1, Latin Extended-A), Greek and Cyrillic letters;
 * other code points are returned as they are. The result has as many UTF-8 bytes as cp. */
uint32_t cp_upper(uint32_t cp);
uint32_t cp_lower(uint32_t cp);
/* Terminal cells of a printable code point: 0, 1 or 2. */
int cp_width(uint32_t cp);
/* Cells a code point occupies when drawn at display column col
 * (tabs expand to the next stop, control characters show as ^X). */
int char_cols(uint32_t cp, size_t col, int tabw);

/* Display column reached after the first `upto` bytes of s. */
size_t utf8_cols(const char *s, size_t len, size_t upto, int tabw);
/* Byte offset of the character covering display column col (len if past end). */
size_t utf8_byte_at_col(const char *s, size_t len, size_t col, int tabw);

/* Offset after the code point at i / start of the code point before i. */
size_t utf8_next(const char *s, size_t len, size_t i);
size_t utf8_prev(const char *s, size_t i);
/* Same, but a base character and its combining marks move together. */
size_t grapheme_next(const char *s, size_t len, size_t i);
size_t grapheme_prev(const char *s, size_t len, size_t i);

/* Simple lower-casing of a code point (ASCII, Latin-1/Extended-A, Greek,
 * Cyrillic), independent of the locale. */
uint32_t cp_fold(uint32_t cp);

#endif
