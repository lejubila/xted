#ifndef XTED_THEMEEDIT_H
#define XTED_THEMEEDIT_H

#include "theme.h"

#include <stddef.h>

/* The theme editor: a panel on the right with the colours of a theme. The rest of the screen has
 * the copy being changed (Editor.theme points to it), the panel the theme it started from, so
 * that a wrong colour never hides it; a page of sample text is shown while it is open. */

#define TED_W 38                /* the columns of the panel */

enum { TED_HUE, TED_SAT, TED_LIGHT };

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
    int typing;                 /* a colour is being typed: shown as it becomes one */
    Rgb before;                 /* the colour before the typing, and the background's state */
    int before_bg;
    struct Doc *preview, *preview_md;   /* the pages of sample text */
    struct Doc *back;           /* the document shown before */
    struct Win *win2;           /* the pane made for the Markdown page, or NULL */
} ThemeEdit;

struct Editor;

/* The geometry of the panel: its first column and row, its rows and those of the list. */
void ted_geom(const struct Editor *e, int *x0, int *y0, int *h, int *listh);
/* 1 when the entry i differs from the theme it started from. */
int ted_changed(const ThemeEdit *t, size_t i);

#endif
