#include "menu.h"
#include "hex.h"
#include "commands.h"
#include "i18n.h"
#include "keymap.h"
#include "syntax.h"
#include "utf8.h"

#include <stdio.h>
#include <string.h>

/* the menus that remember their last item: Editor.menu.run */
#define MENU_RUN ((int)(sizeof ((Editor *)0)->menu.run / sizeof (int)))

/* The menus: the ids of their commands, "-" between two sections. Every command of commands[]
 * is in one of them (tests/test_core.c checks it), but F10 itself. */
static const char *const m_file[] = {
    "new_file", "open", "quick_open", "recent_files", "recover_files", "-", "save", "save_as",
    "save_all", "save_no_format", "save_encoding", "reopen_encoding", "-", "close_buffer", "-",
    "quit", NULL
};
static const char *const m_edit[] = {
    "undo", "redo", "-", "cut", "copy", "paste", "paste_older",
    "clip_history", "clip_clear", "-", "delete_word_left", "delete_word_right", "-",
    "upper_case", "lower_case", "title_case", "-", "comment", "filter",
    "format", "formatter", "-", "snippet_insert", "snippet_from_selection", "snippet_edit",
    "snippet_copy", NULL
};
static const char *const m_select[] = {
    "select_all", "select_line", "select_word", "select_mode", "select_home", "select_end", "-",
    "move_up", "move_down", "duplicate_up", "duplicate_down", "delete_lines", "join_lines", "-",
    "cursor_above", "cursor_below", "cursor_next", "cursor_all", NULL
};
static const char *const m_search[] = {
    "find", "replace", "find_files", "find_next", "find_prev", "-", "goto_line", "line_start",
    "line_end", "file_start", "file_end", "symbols",
    "goto_tag", "match", "-", "jump_back", "jump_forward", NULL
};
static const char *const m_view[] = {
    "buffers", "next_buffer", "prev_buffer", "buffer_1", "buffer_2", "buffer_3", "buffer_4",
    "buffer_5", "buffer_6", "buffer_7", "buffer_8", "buffer_last", "-", "split_v", "split_h",
    "close_win", "next_win", "prev_win", "resize_mode", "equalize_wins", "-", "toggle_tree", "-",
    "fold", "fold_all", "unfold_all", "-", "toggle_numbers", "toggle_invisibles", "toggle_wrap",
    "toggle_scope", "-",
    "hex", "hex_compare", "hex_compare_list", "-", "theme", "theme_edit", "redraw", NULL
};
static const char *const m_tools[] = {
    "run", "run_again", "run_stop", "next_error", "prev_error", "-", "git_blame", "git_diff",
    "git_refresh", "-", "json_check", "json_format", "json_compact", "-", "palette", NULL
};
static const char *const m_macro[] = {
    "macro_record", "macro_play", "macro_repeat", "macro_lines", "-", "macro_save", "macro_list",
    NULL
};
static const char *const m_ai[] = {
    "ai_ask", "ai_chat", "-", "ai_explain", "ai_document", "ai_fix", "-", "ai_new_chat", "ai_stop",
    "-", "ai_model", "ai_chat_side",
    NULL
};
static const char *const m_md[] = {
    "md_preview", "-", "md_bold", "md_italic", "md_code", "md_link", "md_list", "-", "md_h1",
    "md_h2", "md_h3", "md_h4", "md_h5", "md_h6", "md_h0", NULL
};
static const char *const m_options[] = {
    "toggle_mouse", "toggle_autosuggest", "toggle_autopair", "toggle_overwrite", "toggle_git",
    "toggle_clipboard", "toggle_menubar", "toggle_recover", "toggle_update_check",
    "-", "indent_tabs", "indent_spaces_2",
    "indent_spaces_4", "indent_spaces_8", "indent_detect", "indent_to_spaces", "indent_to_tabs",
    "-", "colors", "glyphs", "keybar", "images", "keyboard_shortcuts", "language", "-",
    "save_settings",
    NULL
};
static const char *const m_help[] = { "help", "about", "check_updates", NULL };

enum { M_MARKDOWN = 8 };                /* shown only for a Markdown document */

static const struct {
    const char *title;
    const char *const *ids;
} table[] = {
    { N_("File"), m_file },
    { N_("Edit"), m_edit },
    { N_("Selection"), m_select },
    { N_("Search"), m_search },
    { N_("View"), m_view },
    { N_("Tools"), m_tools },
    { N_("Macro"), m_macro },
    { N_("AI"), m_ai },
    { N_("Markdown"), m_md },
    { N_("Options"), m_options },
    { N_("Help"), m_help },
};

/* The buttons, from the left; a narrow screen drops them from the end. */
static const char *const buttons[] = {
    "jump_back", "jump_forward", "save", "undo", "redo", "find"
};

int menu_count(void)
{
    return (int)(sizeof table / sizeof table[0]);
}

const char *menu_title(int m)
{
    return tr(table[m].title);
}

int menu_items(int m, int *cmd, int max)
{
    /* resolved once: the table of the commands does not change */
    static int ids[MENU_MAX][MENU_ITEMS_MAX], nids[MENU_MAX];
    static int ready;
    int i, k;

    if (!ready) {
        for (i = 0; i < menu_count(); i++)
            for (k = 0; table[i].ids[k] && nids[i] < MENU_ITEMS_MAX; k++)
                ids[i][nids[i]++] = strcmp(table[i].ids[k], "-") == 0
                                        ? MENU_SEP : command_by_id(table[i].ids[k]);
        ready = 1;
    }
    for (k = 0; k < nids[m] && k < max; k++)
        cmd[k] = ids[m][k];
    return k;
}

int menu_bar_shown(const Editor *e)
{
    return (e->cfg.menubar != 0 || e->menu.open >= 0) && e->rows >= 10 && !e->viewer;
}

static int is_markdown(const Editor *e)
{
    return e->doc->syn && strcmp(syn_name(e->doc->syn), "Markdown") == 0;
}

static int cols_of(const char *s)
{
    return (int)utf8_cols(s, strlen(s), strlen(s), 8);
}

static const char *button_label(const Editor *e, const char *id)
{
    /* ◄ ► are in the fonts of Windows and PuTTY, and have no emoji form (◀ ▶ have one, two
     * cells wide in Windows Terminal); for undo and redo those fonts have no symbol: words */
    int u = e->glyphs != GLYPHS_ASCII;

    if (strcmp(id, "jump_back") == 0)
        return u ? "\xe2\x97\x84" : "<";
    if (strcmp(id, "jump_forward") == 0)
        return u ? "\xe2\x96\xba" : ">";
    if (strcmp(id, "undo") == 0)
        return tr("Undo");
    if (strcmp(id, "redo") == 0)
        return tr("Redo");
    if (strcmp(id, "save") == 0)
        return tr("Save");
    return tr("Find");
}

void menu_bar_layout(const Editor *e, MenuBar *b)
{
    int i, x = 1, need = 0, right, all = 1;

    memset(b, 0, sizeof *b);
    for (i = 0; i < menu_count() && b->n < MENU_MAX; i++) {
        int w = cols_of(menu_title(i)) + 2;

        if (i == M_MARKDOWN && !is_markdown(e))
            continue;
        if (x + w > e->cols) {
            all = 0;                    /* the rest stays reachable with the arrows */
            break;
        }
        b->menu[b->n] = i;
        b->x0[b->n] = x;
        b->x1[b->n] = x + w;
        b->n++;
        x += w;
    }
    /* the buttons on the right, one blank between them, two before the first */
    for (i = 0; i < MENU_BUTTONS; i++) {
        b->label[i] = button_label(e, buttons[i]);
        need += cols_of(b->label[i]) + 2;
    }
    b->nb = all ? MENU_BUTTONS : 0;     /* the menus first */
    while (b->nb > 0 && x + 1 + need > e->cols)
        need -= cols_of(b->label[--b->nb]) + 2;
    right = e->cols - need;
    for (i = 0; i < b->nb; i++) {
        b->cmd[i] = command_by_id(buttons[i]);
        b->bx0[i] = right;
        b->bx1[i] = right + cols_of(b->label[i]) + 2;
        right = b->bx1[i];
    }
}

/* The item text: the name, and the value of a setting that is not on or off. */
void menu_item_name(const Editor *e, int cmd, char *out, size_t n)
{
    char val[64];

    if (command_state(e, cmd, val, sizeof val) == 2)
        snprintf(out, n, "%s: %s", tr(commands[cmd].name), val);
    else
        snprintf(out, n, "%s", tr(commands[cmd].name));
}

void menu_item_keys(const Editor *e, const MenuDrop *d, int cmd, char *out, size_t n)
{
    keymap_label_sep(&e->km, cmd, e->glyphs != GLYPHS_ASCII ? " \xc2\xb7 " : " / ",
                     (size_t)d->nkeys, out, n);
}

int menu_drop_layout(const Editor *e, MenuDrop *d)
{
    MenuBar b;
    int i, keyw = 0, room, most = 0;
    char name[160], key[160];
    Key k;

    memset(d, 0, sizeof *d);
    if (e->menu.open < 0)
        return 0;
    menu_bar_layout(e, &b);
    d->n = menu_items(e->menu.open, d->cmd, MENU_ITEMS_MAX);
    /* the items hidden now go, and a separator left with nothing after it */
    for (i = keyw = 0; i < d->n; i++)
        if (d->cmd[i] == MENU_SEP ? keyw > 0 && d->cmd[keyw - 1] != MENU_SEP
                                  : !command_hidden(e, d->cmd[i]))
            d->cmd[keyw++] = d->cmd[i];
    while (keyw > 0 && d->cmd[keyw - 1] == MENU_SEP)
        keyw--;
    d->n = keyw;
    for (i = 0; i < d->n; i++) {
        int nk = 0;

        if (d->cmd[i] < 0)
            continue;
        menu_item_name(e, d->cmd[i], name, sizeof name);
        if (cols_of(name) > d->namew)
            d->namew = cols_of(name);
        while (keymap_nth(&e->km, d->cmd[i], (size_t)nk, &k))
            nk++;
        if (nk > most)
            most = nk;
    }
    /* every key of an item while the list fits the screen, then fewer, down to one */
    for (d->nkeys = most; d->nkeys >= 1; d->nkeys--) {
        keyw = 0;
        for (i = 0; i < d->n; i++) {
            if (d->cmd[i] < 0)
                continue;
            menu_item_keys(e, d, d->cmd[i], key, sizeof key);
            if (cols_of(key) > keyw)
                keyw = cols_of(key);
        }
        /* " ✓ name   key " */
        if (d->nkeys == 1 || 3 + d->namew + (keyw ? 3 + keyw : 0) + 1 <= e->cols)
            break;
    }
    if (d->nkeys < 0)
        d->nkeys = 0;
    d->w = 3 + d->namew + (keyw ? 3 + keyw : 0) + 1;
    if (d->w > e->cols)
        d->w = e->cols;
    d->x = e->cols;                     /* not on the bar: at the right edge */
    for (i = 0; i < b.n; i++)
        if (b.menu[i] == e->menu.open)
            d->x = b.x0[i];
    if (d->x + d->w > e->cols)
        d->x = e->cols - d->w;
    d->y = e->menu_y + 1;
    room = e->rows - EDITOR_BOTTOM(e) - d->y;
    d->h = d->n < room ? d->n : room;
    if (d->h < 1)
        d->h = 1;
    return 1;
}

static int has_file(const Doc *d)
{
    return (d->buf.path && !d->scratch) || d->diff_src;
}

int menu_enabled(const Editor *e, int cmd)
{
    const char *id;
    const Undo *u = &e->doc->buf.undo;

    if (cmd < 0)
        return 0;
    id = commands[cmd].id;
    if (e->doc->hex && !editor_hex_cmd_on(cmd))
        return 0;
    if (e->doc->img && !editor_img_cmd_on(cmd))
        return 0;
    if (strcmp(id, "hex") == 0 || strcmp(id, "hex_compare") == 0)
        return e->doc->hex || e->doc->img || (has_file(e->doc) && !e->doc->buf.is_new);
    if (strcmp(id, "hex_compare_list") == 0)
        return e->hcmp.a != NULL;
    if (e->doc->hex && (strcmp(id, "undo") == 0 || strcmp(id, "redo") == 0))
        return !e->doc->readonly && (id[0] == 'u' ? e->doc->hex->cur > 0
                                                  : e->doc->hex->cur < e->doc->hex->nops);
    if (strcmp(id, "ai_chat_side") == 0)
        return editor_ai_chat_shown(e);
    if (strcmp(id, "undo") == 0)
        return u->cur > 0 || (u->open && u->has_group);
    if (strcmp(id, "redo") == 0)
        return u->cur < u->ngroups && !(u->open && u->has_group);
    if (strcmp(id, "jump_back") == 0)
        return e->njumps > 0 && (e->jumpi > 0 || e->jumpi == e->njumps);
    if (strcmp(id, "jump_forward") == 0)
        return e->jumpi + 1 < e->njumps;
    if (strcmp(id, "run_again") == 0)
        return e->run.cmd[0] != '\0';
    if (strcmp(id, "run_stop") == 0)
        return e->run.on;
    if (strcmp(id, "next_error") == 0 || strcmp(id, "prev_error") == 0)
        return e->run.out != NULL;
    if (strncmp(id, "md_", 3) == 0)
        return is_markdown(e) || (strcmp(id, "md_preview") == 0 && e->doc->md);
    if (strncmp(id, "json_", 5) == 0)
        return e->doc->syn && strcmp(syn_name(e->doc->syn), "JSON") == 0;
    if (strcmp(id, "git_blame") == 0 || strcmp(id, "git_diff") == 0)
        return has_file(e->doc);
    if (strcmp(id, "close_win") == 0 || strcmp(id, "next_win") == 0 ||
        strcmp(id, "prev_win") == 0 || strcmp(id, "resize_mode") == 0 ||
        strcmp(id, "equalize_wins") == 0)
        return layout_count(&e->layout) > 1;
    if (strcmp(id, "next_buffer") == 0 || strcmp(id, "prev_buffer") == 0)
        return e->ndocs > 1;
    if (commands[cmd].modifies)
        return !e->doc->readonly;
    return 1;
}

/* ---- the open menu ------------------------------------------------------------------ */

static void keep_shown(Editor *e, const MenuDrop *d)
{
    if (e->menu.sel < e->menu.top)
        e->menu.top = e->menu.sel;
    if (e->menu.sel >= e->menu.top + d->h)
        e->menu.top = e->menu.sel - d->h + 1;
    if (e->menu.top > d->n - d->h)
        e->menu.top = d->n - d->h;
    if (e->menu.top < 0)
        e->menu.top = 0;
}

/* The next usable item from sel in direction dir (wrapping), or -1. */
static int next_item(const Editor *e, const MenuDrop *d, int sel, int dir)
{
    int i, k = sel;

    for (i = 0; i < d->n; i++) {
        k = (k + dir + d->n) % d->n;
        if (d->cmd[k] >= 0 && menu_enabled(e, d->cmd[k]))
            return k;
    }
    return -1;
}

void menu_open(Editor *e, int m)
{
    MenuDrop d;
    int was = menu_bar_shown(e);

    e->menu.open = m;
    e->menu.top = 0;
    e->menu.sel = -1;
    if (m >= 0 && menu_drop_layout(e, &d)) {
        int i, cmd = m < MENU_RUN ? e->menu.run[m] - 1 : -1;

        e->menu.sel = next_item(e, &d, -1, 1);
        for (i = 0; cmd >= 0 && i < d.n; i++)
            if (d.cmd[i] == cmd && menu_enabled(e, cmd))
                e->menu.sel = i;        /* the item chosen last time, while it can be used */
        if (e->menu.sel >= 0)
            keep_shown(e, &d);
    }
    if (was != menu_bar_shown(e))
        editor_relayout(e);             /* F10 with the bar off shows it while a menu is open */
}

int menu_last(const Editor *e)
{
    int m = e->menu.last;

    return m < 0 || m >= menu_count() || (m == M_MARKDOWN && !is_markdown(e)) ? 0 : m;
}

/* The menu beside the open one (dir -1 or 1), also one that the bar has no room for. */
static void step_menu(Editor *e, int dir)
{
    int n = menu_count(), m = e->menu.open;

    do
        m = (m + dir + n) % n;
    while (m == M_MARKDOWN && !is_markdown(e));
    menu_open(e, m);
}

/* Runs item i of the open menu: the menu closes first, as the command may open a list or ask
 * something; a setting that is switched on or off opens it again, to switch another. */
static void run_item(Editor *e, const MenuDrop *d, int i)
{
    int m = e->menu.open, top = e->menu.top, cmd = d->cmd[i];
    char val[64];
    Key k;

    if (cmd < 0 || !menu_enabled(e, cmd))
        return;
    if (m < MENU_RUN) {
        e->menu.run[m] = cmd + 1;
        e->menu.last = m;
    }
    menu_open(e, -1);
    k.code = KEY_CMD;
    k.mods = cmd;
    editor_key(e, k);
    if (command_state(e, cmd, val, sizeof val) >= 0 && command_state(e, cmd, val, sizeof val) < 2 &&
        !e->picker.on && !e->prompt_on) {
        menu_open(e, m);
        e->menu.sel = i;
        e->menu.top = top;
    }
}

void menu_key(Editor *e, Key k)
{
    MenuDrop d;
    int i;

    if (!menu_drop_layout(e, &d)) {
        menu_open(e, -1);
        return;
    }
    if (k.code == KEY_FOCUS_IN || k.code == KEY_FOCUS_OUT || k.code == KEY_NONE)
        return;
    switch (k.code) {
    case KEY_ESC:
    case KEY_F10:
        menu_open(e, -1);
        return;
    case KEY_LEFT:
    case KEY_RIGHT:
        step_menu(e, k.code == KEY_LEFT ? -1 : 1);
        return;
    case KEY_UP:
    case KEY_DOWN:
        i = next_item(e, &d, e->menu.sel < 0 ? (k.code == KEY_UP ? 0 : -1) : e->menu.sel,
                      k.code == KEY_UP ? -1 : 1);
        if (i >= 0) {
            e->menu.sel = i;
            keep_shown(e, &d);
        }
        return;
    case KEY_HOME:
    case KEY_END:
        i = next_item(e, &d, k.code == KEY_HOME ? d.n - 1 : 0, k.code == KEY_HOME ? 1 : -1);
        if (i >= 0) {
            e->menu.sel = i;
            keep_shown(e, &d);
        }
        return;
    case KEY_ENTER:
        if (e->menu.sel >= 0)
            run_item(e, &d, e->menu.sel);
        return;
    default:
        break;
    }
    if (k.code < 128 && k.code > ' ' && !(k.mods & (MOD_CTRL | MOD_ALT))) {
        /* a letter: the next usable item whose name starts with it */
        char name[160];
        int c = k.code >= 'A' && k.code <= 'Z' ? (int)k.code + 32 : (int)k.code, s = e->menu.sel;

        for (i = 0; i < d.n; i++) {
            s = (s + 1 + d.n) % d.n;
            if (d.cmd[s] < 0 || !menu_enabled(e, d.cmd[s]))
                continue;
            menu_item_name(e, d.cmd[s], name, sizeof name);
            if (name[0] == c || name[0] + 32 == c) {
                e->menu.sel = s;
                keep_shown(e, &d);
                return;
            }
        }
        return;
    }
    /* any other key closes the menu and does what it does */
    menu_open(e, -1);
    editor_key(e, k);
}

int menu_mouse(Editor *e, const MouseEv *ev)
{
    MenuBar b;
    MenuDrop d;
    int i, open = e->menu.open >= 0;

    if (!menu_bar_shown(e))
        return 0;
    if (open && menu_drop_layout(e, &d) && ev->x >= d.x && ev->x < d.x + d.w &&
        ev->y >= d.y && ev->y < d.y + d.h) {
        i = e->menu.top + (ev->y - d.y);
        if (ev->kind == MOUSE_WHEEL_UP || ev->kind == MOUSE_WHEEL_DOWN) {
            e->menu.top += ev->kind == MOUSE_WHEEL_UP ? -3 : 3;
            if (e->menu.top > d.n - d.h)
                e->menu.top = d.n - d.h;
            if (e->menu.top < 0)
                e->menu.top = 0;
        } else if (((ev->kind == MOUSE_PRESS && ev->button == 0) || ev->kind == MOUSE_DRAG) &&
                   i < d.n) {
            e->menu.sel = i;            /* also dragged from the title, as on a desktop */
        } else if (ev->kind == MOUSE_RELEASE && i < d.n && i == e->menu.sel) {
            run_item(e, &d, i);         /* on the release, as a desktop menu does */
        }
        return 1;
    }
    if (ev->y == e->menu_y && ev->kind == MOUSE_PRESS && ev->button == 0) {
        menu_bar_layout(e, &b);
        for (i = 0; i < b.n; i++)
            if (ev->x >= b.x0[i] && ev->x < b.x1[i]) {
                menu_open(e, open && e->menu.open == b.menu[i] ? -1 : b.menu[i]);
                return 1;
            }
        for (i = 0; i < b.nb; i++)
            if (ev->x >= b.bx0[i] && ev->x < b.bx1[i]) {
                Key k;

                menu_open(e, -1);
                if (b.cmd[i] >= 0 && menu_enabled(e, b.cmd[i])) {
                    k.code = KEY_CMD;
                    k.mods = b.cmd[i];
                    editor_key(e, k);
                }
                return 1;
            }
        menu_open(e, -1);
        return 1;
    }
    if (ev->y == e->menu_y && (open || ev->kind != MOUSE_DRAG))
        return 1;                       /* nothing else happens on the bar */
    if (open) {
        /* a click elsewhere closes the menu and only that */
        if (ev->kind == MOUSE_PRESS)
            menu_open(e, -1);
        return 1;
    }
    return 0;
}
