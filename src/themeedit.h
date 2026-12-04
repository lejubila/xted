#ifndef XTED_THEMEEDIT_H
#define XTED_THEMEEDIT_H

#include "theme.h"

#include <stddef.h>

/* The theme editor: a panel on the right with the colours of a theme. The rest of the screen has
 * the copy being changed (Editor.theme points to it), the panel the theme it started from, so
 * that a wrong colour never hides it; a page of sample text is shown while it is open. */

#define TED_W 38                /* the columns of the panel */

enum { TED_HUE, TED_SAT, TED_LIGHT };
enum { TED_LIST, TED_PALETTE };

/* The palette under the list: a row of the colours of the theme, one of greys, then six rows of
 * twelve hues from dark to light. A cell not used (the theme has fewer colours) is not ok. */
#define TED_PAL_COLS 12
#define TED_PAL_ROWS 8
#define TED_PAL_N (TED_PAL_COLS * TED_PAL_ROWS)

typedef struct {
    size_t key;                 /* theme_key index */
    Rgb c;
    int has_bg;
} TedUndo;

typedef struct ThemeEdit {
    Theme orig;                 /* the theme it started from: the panel is drawn with it */
    Theme work;                 /* the one being changed: the rest of the screen */
    Theme saved;                /* as last saved (or at the start): to know of changes */
    char name[64];              /* proposed when saving */
    char orig_name[64];
    size_t sel, top;            /* the entry chosen, the first one shown */
    int chan;                   /* TED_*: what Left and Right change */
    int h, s, l;                /* of the entry chosen, kept while it is adjusted */
    TedUndo *undo;
    size_t nundo, capundo;
    long adj;                   /* the entry the last undo step is for while adjusting, or -1 */
    int mode;                   /* TED_LIST, or TED_PALETTE: the arrows move in the palette */
    Rgb pal[TED_PAL_N];
    unsigned char pal_ok[TED_PAL_N];
    size_t psel;                /* the cell chosen in the palette */
    Rgb pal_before;             /* the colour before the palette, and the background's state */
    int pal_before_bg;
    int typing;                 /* a colour is being typed: shown as it becomes one */
    Rgb before;                 /* the colour before the typing, and the background's state */
    int before_bg;
    struct Doc *preview, *preview_md;   /* the pages of sample text */
    struct Doc *back;           /* the document shown before */
    struct Win *win2;           /* the pane made for the Markdown page, or NULL */
} ThemeEdit;

struct Editor;

/* The geometry of the panel (rows from its top): the title, the list from row 1 (listh rows; one:
 * only the entry chosen, when the palette needs the room), a rule, the palette (pal_rows rows from
 * pal_y, 0 when there is no room), and at the bottom the H/S/L line, a sample, a state line. */
typedef struct {
    int x0, y0, h;
    int listh, one;
    int pal_y, pal_rows;
    int hsl_y;
} TedGeom;

void ted_layout(const struct Editor *e, TedGeom *g);
/* The column of the cell col of the palette, from the panel's left. */
#define TED_PAL_X(col) (1 + 3 * (col))
/* 1 when the entry i differs from the theme it started from. */
int ted_changed(const ThemeEdit *t, size_t i);

#endif
