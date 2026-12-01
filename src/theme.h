#ifndef XTED_THEME_H
#define XTED_THEME_H

#include "syntax.h"
#include "util.h"

typedef struct {
    unsigned char r, g, b;
} Rgb;

typedef struct {
    const char *name;
    int has_bg;             /* 0: leave the terminal's own background */
    Rgb fg, bg;
    Rgb cls[SC_COUNT];
    Rgb match;              /* background of search matches */
    Rgb popup, popup_sel;   /* suggestion popup: rows and the highlighted row */
    Rgb git_add, git_mod, git_del;  /* margin marks of the Git indicators */
} Theme;

enum { COLOR_NONE = 0, COLOR_16 = 16, COLOR_256 = 256, COLOR_TRUE = 24 };

/* Number of themes; theme_get wraps around. */
size_t theme_count(void);
const Theme *theme_get(size_t i);
/* Index of the theme with this name (any case), or -1. */
int theme_by_name(const char *name);
/* Adds a theme written as lines of "key value" (name, foreground, background, one line per
 * syntax class, match, popup, popup_sel, git_add, git_mod, git_del); colours are #rrggbb and
 * background may be "none". What is missing comes from the dark theme. Returns 0, or -1 with
 * a message in err. */
int theme_add_user(const char *text, size_t n, char *err, size_t errlen);
/* Adds every file of dir; failures go to report(). Returns how many were added. */
size_t theme_load_dir(const char *dir, void (*report)(const char *msg, void *ctx), void *ctx);
void theme_clear_user(void);

/* The colours a theme file sets, in its order: the key of the file, a name for the user (to be
 * translated) and where the colour is in a Theme. "foreground" also sets the normal class. */
typedef struct {
    const char *key;
    const char *label;
    size_t off;
} ThemeKey;

size_t theme_nkeys(void);
const ThemeKey *theme_key(size_t i);
Rgb *theme_slot(Theme *t, size_t i);
/* t as a theme file called name (what theme_add_user reads). */
void theme_write(const Theme *t, const char *name, SBuf *out);
/* 1 when the user's themes have one called name, 2 when it is one of xted's own, else 0. */
int theme_name_kind(const char *name);

/* Hue in tenths of a degree (0..3599), saturation and lightness in tenths of a percent. */
void theme_rgb_hsl(Rgb c, int *h, int *s, int *l);
Rgb theme_hsl_rgb(int h, int s, int l);

/* From NO_COLOR, COLORTERM and TERM. */
int theme_detect_depth(void);
/* Appends an SGR sequence setting the foreground / background. */
void theme_fg(SBuf *o, int depth, Rgb c);
void theme_bg(SBuf *o, int depth, Rgb c);
/* Colour index of c in the 256-colour palette / the 16 ANSI colours. */
int theme_to_256(Rgb c);
int theme_to_16(Rgb c);

#endif
