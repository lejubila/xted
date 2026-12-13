#ifndef XTED_MENU_H
#define XTED_MENU_H

#include "editor.h"
#include "term.h"

/* The menu bar on the top row: the menus (File, Edit, ...) of the commands of commands[] and,
 * on the right, buttons for a few of them. menu.c knows what is where; render.c draws it from
 * the same geometry. */

#define MENU_MAX 12
#define MENU_BUTTONS 6
#define MENU_ITEMS_MAX 40
#define MENU_SEP (-1)

typedef struct {
    int n;                      /* menus shown on the bar */
    int menu[MENU_MAX];         /* their index in the table */
    int x0[MENU_MAX], x1[MENU_MAX];     /* columns of their titles, [x0, x1) */
    int nb;
    int cmd[MENU_BUTTONS];      /* the buttons: a command each */
    int bx0[MENU_BUTTONS], bx1[MENU_BUTTONS];
    const char *label[MENU_BUTTONS];
} MenuBar;

/* The open menu as a list under its title. */
typedef struct {
    int n;                      /* items, separators (MENU_SEP) included */
    int cmd[MENU_ITEMS_MAX];
    int x, y, w, h;             /* screen cells of the list, h rows of items shown */
    int namew;                  /* width of the names' column */
    int nkeys;                  /* keys shown per item (all of them while they fit), 0: none */
} MenuDrop;

/* The number of menus of the table, and the title of one (translated). */
int menu_count(void);
const char *menu_title(int m);
/* The commands of menu m, MENU_SEP between the sections; returns how many. */
int menu_items(int m, int *cmd, int max);

/* Whether the bar takes the top row: the setting, or a menu opened with F10. */
int menu_bar_shown(const Editor *e);
void menu_bar_layout(const Editor *e, MenuBar *b);
/* The list of the open menu; 0 if none is open. */
int menu_drop_layout(const Editor *e, MenuDrop *d);
/* The keys of item cmd as the list shows them ("F3 · Alt+N"); empty if it has none. */
void menu_item_keys(const Editor *e, const MenuDrop *d, int cmd, char *out, size_t n);
/* Whether a command can be used now (a greyed item, a dimmed button otherwise). */
int menu_enabled(const Editor *e, int cmd);
/* The text of an item: its name, with the value of a setting that has one ("Colors: auto"). */
void menu_item_name(const Editor *e, int cmd, char *out, size_t n);

/* Opens menu m (an index of the table) with its first usable item chosen; -1 closes. */
void menu_open(Editor *e, int m);
/* The menu F10 opens: the one of the item run last (File before any). */
int menu_last(const Editor *e);
/* A key while a menu is open. */
void menu_key(Editor *e, Key k);
/* A mouse event on the bar or while a menu is open. Returns 0 if it is not for the menu. */
int menu_mouse(Editor *e, const MouseEv *ev);

#endif
