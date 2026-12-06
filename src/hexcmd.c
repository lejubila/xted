/* The hex editor on the Editor: a document with Doc.hex shows its bytes (render.c, hex_row),
 * takes its keys here before the text's, and goes back to text with the same command. */
#include "commands.h"
#include "edit.h"
#include "editor.h"
#include "hex.h"
#include "image.h"
#include "i18n.h"
#include "utf8.h"
#include "util.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---- geometry ------------------------------------------------------------------------------ */

int editor_hex_offw(const Doc *d)
{
    size_t n = d->hex ? hex_size(d->hex) : 0;
    int k = 1;

    while (n >= 16) {
        n /= 16;
        k++;
    }
    return k < 8 ? 8 : k;
}

/* The column after the hex part of a row of n bytes: there the text part begins with '|'. */
static int hex_end(int offw, int n)
{
    return offw + 2 + 3 * n + (n - 1) / 8;
}

int editor_hex_per_row(const Win *w)
{
    int tw = win_text_w(w), offw = editor_hex_offw(w->doc), n;

    for (n = 16; n > 1 && hex_end(offw, n) + n + 2 > tw; n /= 2)
        ;
    return n;
}

int editor_hex_x(const Win *w, int i, int ascii)
{
    int offw = editor_hex_offw(w->doc), n = editor_hex_per_row(w);

    return ascii ? hex_end(offw, n) + 1 + i : offw + 2 + 3 * i + i / 8;
}

int editor_hex_cell(const Win *w, int x, int y, size_t *off, int *ascii)
{
    int offw = editor_hex_offw(w->doc), n = editor_hex_per_row(w), end = hex_end(offw, n), i, k;
    size_t size = hex_size(w->doc->hex);

    if (x > end) {
        i = x - end - 1;
        *ascii = 1;
    } else {
        for (i = 0, k = 1; k < n; k++)
            if (x >= offw + 2 + 3 * k + k / 8)
                i = k;
        *ascii = 0;
    }
    if (i >= n)
        i = n - 1;
    *off = (w->view.htop + (size_t)(y > 0 ? y : 0)) * (size_t)n + (size_t)i;
    if (*off > size)
        *off = size;
    return 1;
}

static size_t win_rows(const Win *w)
{
    return w->h > 1 ? (size_t)w->h - 1 : 1;
}

void editor_hex_scroll(Win *w, int active)
{
    View *v = &w->view;
    size_t size = hex_size(w->doc->hex), n = (size_t)editor_hex_per_row(w), rows = win_rows(w);
    size_t last = size / n, row;

    if (v->hoff > size)
        v->hoff = size;
    if (v->hanchor > size)
        v->hanchor = size;
    row = v->hoff / n;
    if (active && row < v->htop)
        v->htop = row;
    else if (active && row >= v->htop + rows)
        v->htop = row - rows + 1;
    if (v->htop + rows > last + 1)
        v->htop = last + 1 > rows ? last + 1 - rows : 0;
}

void editor_hex_wheel(Win *w, int n)
{
    View *v = &w->view;
    size_t per = (size_t)editor_hex_per_row(w), rows = win_rows(w), row;
    size_t last = hex_size(w->doc->hex) / per;

    if (n < 0)
        v->htop = v->htop > (size_t)-n ? v->htop - (size_t)-n : 0;
    else
        v->htop += (size_t)n;
    if (v->htop + rows > last + 1)
        v->htop = last + 1 > rows ? last + 1 - rows : 0;
    /* the cursor comes along when it would be left out of the pane */
    row = v->hoff / per;
    if (row < v->htop)
        v->hoff = v->htop * per + v->hoff % per;
    else if (row >= v->htop + rows)
        v->hoff = (v->htop + rows - 1) * per + v->hoff % per;
    if (v->hoff > hex_size(w->doc->hex))
        v->hoff = hex_size(w->doc->hex);
    v->hlow = 0;
}

/* ---- the status line ----------------------------------------------------------------------- */

void editor_hex_status(const Editor *e, const Doc *d, const View *v, char *out, size_t n,
                       size_t width)
{
    HexBuf *h = d->hex;
    size_t size = hex_size(h), off = v->hoff;
    unsigned char b[4];
    size_t got = hex_read(h, off, b, 4);
    const char *mode = d->readonly ? tr("RO") : h->ins ? tr("INS") : tr("OVR");
    char u8[16] = "", u16[24] = "", u32[48] = "", be[48] = "", pos[96];
    int i;

    snprintf(pos, sizeof pos, "0x%0*zX  %zu / %zu", editor_hex_offw(d), off, off, size);
    if ((d == e->hcmp.a || d == e->hcmp.b) && e->hcmp.counted) {
        size_t l = strlen(pos);

        snprintf(pos + l, sizeof pos - l, tr("  %zu differences"), e->hcmp.nranges);
    }
    if (got >= 1)
        snprintf(u8, sizeof u8, "  u8 %u", b[0]);
    if (got >= 2) {
        snprintf(u16, sizeof u16, "  u16 %u", b[0] | b[1] << 8);
        snprintf(be, sizeof be, "  BE u16 %u", b[0] << 8 | b[1]);
    }
    if (got >= 4) {
        unsigned long u = (unsigned long)b[0] | (unsigned long)b[1] << 8 |
                          (unsigned long)b[2] << 16 | (unsigned long)b[3] << 24;
        unsigned long ub = (unsigned long)b[3] | (unsigned long)b[2] << 8 |
                           (unsigned long)b[1] << 16 | (unsigned long)b[0] << 24;

        /* the signed value only when it differs */
        if (u > 0x7fffffffUL)
            snprintf(u32, sizeof u32, "  u32 %lu  i32 %ld", u, -(long)(0xffffffffUL - u) - 1);
        else
            snprintf(u32, sizeof u32, "  u32 %lu", u);
        snprintf(be + strlen(be), sizeof be - strlen(be), "  u32 %lu", ub);
    }
    /* the most that fits: big endian too, little endian, fewer values, the position */
    for (i = 0; i < 6; i++) {
        switch (i) {
        case 0: snprintf(out, n, " %s%s%s%s%s  %s ", mode, u8, u16, u32, be, pos); break;
        case 1: snprintf(out, n, " %s%s%s%s  %s ", mode, u8, u16, u32, pos); break;
        case 2: snprintf(out, n, " %s%s%s  %s ", mode, u8, u16, pos); break;
        case 3: snprintf(out, n, " %s%s  %s ", mode, u8, pos); break;
        case 4: snprintf(out, n, " %s  %s ", mode, pos); break;
        default: snprintf(out, n, " 0x%zX ", off); break;
        }
        if (strlen(out) <= width)
            return;
    }
    out[0] = '\0';
}

/* ---- editing ------------------------------------------------------------------------------- */

static View *hview(Editor *e)
{
    return &e->layout.active->view;
}

/* The selection as [*a, *b), 0 when there is none. */
static int sel_range(const View *v, size_t *a, size_t *b)
{
    if (!v->hsel || v->hanchor == v->hoff)
        return 0;
    *a = v->hanchor < v->hoff ? v->hanchor : v->hoff;
    *b = v->hanchor < v->hoff ? v->hoff : v->hanchor;
    return 1;
}

static void moved(Editor *e, size_t to, int shift)
{
    View *v = hview(e);
    size_t size = hex_size(e->doc->hex);

    if (shift && !v->hsel) {
        v->hsel = 1;
        v->hanchor = v->hoff;
    } else if (!shift) {
        v->hsel = 0;
    }
    v->hoff = to > size ? size : to;
    v->hlow = 0;
}

/* The change is done: the tab and the exit know the document as modified. */
static void changed(Editor *e)
{
    e->doc->buf.modified = hex_dirty(e->doc->hex);
}

static int refused(Editor *e)
{
    if (!e->doc->readonly)
        return 0;
    if (e->doc->hex->big)
        editor_set_err(e, MSG_TTL_MS, tr("The file is larger than %zu MB: read-only in hex"),
                       HEX_MEM_MAX >> 20);
    else
        editor_set_err(e, MSG_TTL_MS, "%s",
                       tr("File is read-only (Alt+S to save under another name)"));
    return 1;
}

static int delete_sel(Editor *e)
{
    View *v = hview(e);
    size_t a, b;

    if (!sel_range(v, &a, &b))
        return 0;
    hex_replace(e->doc->hex, a, b - a, NULL, 0);
    v->hoff = a;
    v->hsel = 0;
    v->hlow = 0;
    return 1;
}

/* n bytes at the cursor: inserted, or over the bytes there (beyond the end they are added). */
static void put_bytes(Editor *e, const unsigned char *s, size_t n)
{
    HexBuf *h = e->doc->hex;
    View *v = hview(e);
    size_t size, over;

    if (h->ins)
        delete_sel(e);
    v->hsel = 0;
    size = hex_size(h);
    over = h->ins ? 0 : size - v->hoff < n ? size - v->hoff : n;
    hex_replace(h, v->hoff, over, s, n);
    v->hoff += n;
    v->hlow = 0;
}

static void type_digit(Editor *e, int d)
{
    HexBuf *h = e->doc->hex;
    View *v = hview(e);
    size_t off;
    unsigned char b;

    if (h->ins)
        delete_sel(e);
    v->hsel = 0;
    off = v->hoff;
    if (!v->hlow) {
        if (h->ins || off >= hex_size(h)) {
            b = (unsigned char)(d << 4);
            hex_replace(h, off, 0, &b, 1);
        } else {
            b = (unsigned char)((hex_get(h, off) & 0x0f) | d << 4);
            hex_replace(h, off, 1, &b, 1);
        }
        v->hlow = 1;
    } else {
        b = (unsigned char)((hex_get(h, off) & 0xf0) | d);
        hex_replace(h, off, 1, &b, 1);
        v->hlow = 0;
        v->hoff = off + 1;
    }
}

static int digit_of(uint32_t c)
{
    if (c >= '0' && c <= '9')
        return (int)(c - '0');
    if (c >= 'a' && c <= 'f')
        return (int)(c - 'a' + 10);
    if (c >= 'A' && c <= 'F')
        return (int)(c - 'A' + 10);
    return -1;
}

/* ---- commands ------------------------------------------------------------------------------ */

static void next_diff(Editor *e, int fwd);

static void copy_sel(Editor *e, int cut)
{
    View *v = hview(e);
    HexBuf *h = e->doc->hex;
    size_t a, b, i, n = 0;
    char *t;

    if (!sel_range(v, &a, &b)) {
        editor_set_msg(e, MSG_TTL_MS, "%s", tr("Select the bytes first (Shift+arrows)"));
        return;
    }
    if (cut && refused(e))
        return;
    if (v->hascii) {
        t = xmalloc(b - a + 1);
        n = hex_read(h, a, (unsigned char *)t, b - a);
    } else {
        t = xmalloc((b - a) * 3 + 1);
        for (i = a; i < b; i++)
            n += (size_t)sprintf(t + n, i > a ? " %02x" : "%02x", hex_get(h, i) & 0xff);
    }
    t[n] = '\0';
    edit_store_clip(e, t, n, cut ? tr("Cut text") : tr("Copied"));
    if (cut) {
        hex_close(h);
        delete_sel(e);
        hex_close(h);
        changed(e);
    }
}

/* text at the cursor: hex digits in the hex column are bytes, anything else its own bytes. */
static void put_text(Editor *e, const char *text, size_t tn)
{
    unsigned char *bytes;
    char *s;
    size_t n;
    int was_hex;

    if (refused(e) || tn == 0)
        return;
    s = xmalloc(tn + 1);
    memcpy(s, text, tn);
    s[tn] = '\0';
    bytes = xmalloc(tn + 1);
    if (!hview(e)->hascii && hex_is_hex(s, tn)) {
        n = hex_parse(s, bytes, tn, &was_hex);
    } else {
        memcpy(bytes, text, tn);
        n = tn;
    }
    hex_close(e->doc->hex);
    put_bytes(e, bytes, n);
    hex_close(e->doc->hex);
    changed(e);
    editor_set_msg(e, MSG_TTL_MS, tr("%zu bytes pasted"), n);
    free(s);
    free(bytes);
}

static void paste(Editor *e)
{
    const ClipEntry *c;

    edit_clip_sync(e);
    if ((c = clip_get(&e->clip, 0)))
        put_text(e, c->text, c->n);
}

static void search(Editor *e, size_t from, int back)
{
    View *v = hview(e);
    unsigned char pat[256];
    int was_hex;
    size_t n = hex_parse(e->hex_find, pat, sizeof pat, &was_hex), at;

    if (n == 0)
        return;
    if (hex_find(e->doc->hex, pat, n, from, back, &at)) {
        v->hoff = at;
        v->hanchor = at + n;
        v->hsel = 1;
        v->hlow = 0;
        editor_set_msg(e, MSG_TTL_MS, tr("Found at 0x%zX (%zu)"), at, at);
    } else {
        editor_set_err(e, MSG_TTL_MS, tr("Not found: %s"), e->hex_find);
    }
}

static void find_ask(Editor *e)
{
    char s[sizeof e->hex_find];

    if (editor_prompt(e, tr("Find bytes (de ad be ef, or a text): "), e->hex_find, s,
                      sizeof s) == 0)
        return;
    snprintf(e->hex_find, sizeof e->hex_find, "%s", s);
    search(e, hview(e)->hoff, 0);
}

/* "0x1A0", "416", "1a0" (hex when it is no decimal), "+16", "-16". */
static int parse_offset(const char *s, size_t cur, size_t *out)
{
    int sign = 0;
    unsigned long long v = 0;
    const char *p;
    int base = 10, any = 0;

    while (*s == ' ')
        s++;
    if (*s == '+' || *s == '-')
        sign = *s++ == '+' ? 1 : -1;
    if (s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) {
        base = 16;
        s += 2;
    }
    for (p = s; *p && *p != ' '; p++)
        if (digit_of((unsigned char)*p) < 0)
            return -1;
        else if (digit_of((unsigned char)*p) > 9)
            base = 16;
    for (; *s && *s != ' '; s++) {
        v = v * (unsigned)base + (unsigned)digit_of((unsigned char)*s);
        any = 1;
    }
    while (*s == ' ')
        s++;
    if (!any || *s)
        return -1;
    if (sign > 0)
        *out = cur + (size_t)v;
    else if (sign < 0)
        *out = (size_t)v > cur ? 0 : cur - (size_t)v;
    else
        *out = (size_t)v;
    return 0;
}

static void goto_offset(Editor *e)
{
    char s[64];
    size_t to;

    if (editor_prompt(e, tr("Go to offset (0x1A0, 416, +16, -16): "), "", s, sizeof s) == 0)
        return;
    if (parse_offset(s, hview(e)->hoff, &to) < 0) {
        editor_set_err(e, MSG_TTL_MS, tr("Not an offset: %s"), s);
        return;
    }
    moved(e, to, 0);
}

/* The commands that have a version here; 0 if id is none of them. */
static int hex_command(Editor *e, const char *id)
{
    HexBuf *h = e->doc->hex;
    View *v = hview(e);
    size_t per = (size_t)editor_hex_per_row(e->layout.active), off, size = hex_size(h);

    if (strcmp(id, "undo") == 0 || strcmp(id, "redo") == 0) {
        int u = id[0] == 'u';

        if (refused(e))
            return 1;
        if (!(u ? hex_undo(h, &off) : hex_redo(h, &off))) {
            editor_set_msg(e, MSG_TTL_MS, "%s", u ? tr("Nothing to undo") : tr("Nothing to redo"));
            return 1;
        }
        moved(e, off, 0);
        changed(e);
    } else if (strcmp(id, "copy") == 0 || strcmp(id, "cut") == 0) {
        copy_sel(e, id[1] == 'u');
    } else if (strcmp(id, "paste") == 0) {
        paste(e);
    } else if (strcmp(id, "select_all") == 0) {
        v->hanchor = 0;
        v->hoff = size;
        v->hsel = 1;
    } else if (strcmp(id, "find") == 0) {
        find_ask(e);
    } else if (strcmp(id, "find_next") == 0 || strcmp(id, "find_prev") == 0) {
        if (!e->hex_find[0])
            find_ask(e);
        else if (id[5] == 'n')
            search(e, v->hoff + 1, 0);
        else
            search(e, v->hoff == 0 ? (size_t)-1 : v->hoff - 1, 1);
    } else if (strcmp(id, "goto_line") == 0) {
        goto_offset(e);
    } else if (strcmp(id, "file_start") == 0 || strcmp(id, "file_end") == 0) {
        moved(e, id[5] == 's' ? 0 : size, 0);
    } else if (strcmp(id, "line_start") == 0 || strcmp(id, "select_home") == 0) {
        moved(e, v->hoff - v->hoff % per, id[0] == 's');
    } else if (strcmp(id, "line_end") == 0 || strcmp(id, "select_end") == 0) {
        moved(e, v->hoff - v->hoff % per + per - (id[0] == 's' ? 0 : 1), id[0] == 's');
    } else if (strcmp(id, "toggle_overwrite") == 0) {
        h->ins = !h->ins;
        editor_set_msg(e, MSG_TTL_MS, "%s", h->ins ? tr("Hex: typing inserts bytes")
                                                   : tr("Hex: typing overwrites bytes"));
    } else {
        return 0;
    }
    return 1;
}

/* What works in a hex document as everywhere: files, buffers, panes, the settings of the editor
 * (not of the text). */
static const char *const plain_ids[] = {
    "save", "save_as", "save_all", "new_file", "open", "quick_open", "recent_files",
    "recover_files", "quit", "buffers", "close_buffer", "next_buffer", "prev_buffer", "split_v",
    "split_h", "resize_mode", "equalize_wins", "close_win", "next_win", "prev_win", "toggle_tree",
    "find_files", "run", "run_again", "run_stop", "next_error", "prev_error", "ai_stop",
    "hex_compare", "hex_compare_list",
    "ai_model", "help", "about", "palette", "menu", "redraw", "hex", "toggle_mouse",
    "toggle_menubar", "toggle_recover", "toggle_clipboard", "theme", "theme_edit", "colors",
    "glyphs", "keybar", "images", "language", "keyboard_shortcuts"
};
static const char *const own_ids[] = {
    "undo", "redo", "copy", "cut", "paste", "select_all", "find", "find_next", "find_prev",
    "goto_line", "file_start", "file_end", "line_start", "line_end", "select_home",
    "select_end", "toggle_overwrite"
};

static int in_list(const char *const *l, size_t n, int idx)
{
    size_t i;

    if (idx < 0 || (size_t)idx >= ncommands)
        return 0;
    for (i = 0; i < n; i++)
        if (strcmp(commands[idx].id, l[i]) == 0)
            return 1;
    return 0;
}

int editor_hex_cmd_ok(int idx)
{
    return in_list(plain_ids, sizeof plain_ids / sizeof plain_ids[0], idx);
}

int editor_hex_cmd_on(int idx)
{
    return editor_hex_cmd_ok(idx) || in_list(own_ids, sizeof own_ids / sizeof own_ids[0], idx);
}

int editor_hex_key(Editor *e, Key k)
{
    HexBuf *h = e->doc->hex;
    View *v = hview(e);
    Win *w = e->layout.active;
    size_t per = (size_t)editor_hex_per_row(w), rows = win_rows(w), size = hex_size(h);
    int cmd = k.code == KEY_CMD ? (k.mods >= 0 && (size_t)k.mods < ncommands ? k.mods : -1)
                                : keymap_find(&e->km, k);
    int shift = (k.mods & MOD_SHIFT) != 0, plain = !(k.mods & (MOD_CTRL | MOD_ALT)), d;

    if (k.code == KEY_NONE)
        return 0;
    if (cmd >= 0) {
        const char *id = commands[cmd].id;

        /* F8 and Shift+F8 go to the differences of a comparison, else to the errors */
        if ((strcmp(id, "next_error") == 0 || strcmp(id, "prev_error") == 0) &&
            (e->doc == e->hcmp.a || e->doc == e->hcmp.b)) {
            hex_close(h);
            next_diff(e, id[0] == 'n');
            return 1;
        }
        if (editor_hex_cmd_ok(cmd))
            return 0;                       /* as everywhere, by handle_key_now */
        hex_close(h);
        if (!hex_command(e, commands[cmd].id))
            editor_set_err(e, MSG_TTL_MS, tr("%s: not available in the hex view"),
                           tr(commands[cmd].name));
        return 1;
    }
    switch (k.code) {
    case KEY_LEFT:
        hex_close(h);
        moved(e, v->hlow ? v->hoff : v->hoff > 0 ? v->hoff - 1 : 0, shift);
        return 1;
    case KEY_RIGHT:
        hex_close(h);
        moved(e, v->hoff + 1, shift);
        return 1;
    case KEY_UP:
        hex_close(h);
        moved(e, v->hoff >= per ? v->hoff - per : v->hoff, shift);
        return 1;
    case KEY_DOWN:
        hex_close(h);
        moved(e, v->hoff + per <= size ? v->hoff + per : v->hoff, shift);
        return 1;
    case KEY_PGUP:
        hex_close(h);
        moved(e, v->hoff >= per * rows ? v->hoff - per * rows : v->hoff % per, shift);
        v->htop = v->htop > rows ? v->htop - rows : 0;
        return 1;
    case KEY_PGDN:
        hex_close(h);
        moved(e, v->hoff + per * rows <= size ? v->hoff + per * rows : size, shift);
        v->htop += rows;
        return 1;
    case KEY_HOME:
        hex_close(h);
        moved(e, (k.mods & MOD_CTRL) ? 0 : v->hoff - v->hoff % per, shift);
        return 1;
    case KEY_END:
        hex_close(h);
        moved(e, (k.mods & MOD_CTRL) ? size : v->hoff - v->hoff % per + per - (shift ? 0 : 1),
              shift);
        return 1;
    case KEY_TAB:
        hex_close(h);
        v->hascii = !v->hascii;
        v->hlow = 0;
        return 1;
    case KEY_PASTE: {
        size_t n;
        const char *t = term_paste_text(&n);

        put_text(e, t, n);
        return 1;
    }
    case KEY_ESC:
        v->hsel = 0;
        v->hlow = 0;
        return 1;
    case KEY_BACKSPACE:
    case KEY_DEL:
        hex_close(h);
        if (refused(e))
            return 1;
        if (!delete_sel(e)) {
            if (k.code == KEY_DEL && v->hoff < size) {
                hex_replace(h, v->hoff, 1, NULL, 0);
            } else if (k.code == KEY_BACKSPACE && v->hlow) {
                v->hlow = 0;
            } else if (k.code == KEY_BACKSPACE && v->hoff > 0) {
                hex_replace(h, v->hoff - 1, 1, NULL, 0);
                v->hoff--;
            }
        }
        v->hlow = 0;
        hex_close(h);
        changed(e);
        return 1;
    default:
        break;
    }
    if (plain && k.code >= 0x20 && k.code < KEY_SPECIAL && k.code != 0x7f &&
        !(k.code >= 0x80 && k.code < 0xa0)) {
        if (refused(e))
            return 1;
        if (v->hascii) {
            char b[4];
            int n = utf8_encode((uint32_t)k.code, b);

            put_bytes(e, (const unsigned char *)b, (size_t)n);
        } else if ((d = digit_of((uint32_t)k.code)) >= 0) {
            type_digit(e, d);
        } else {
            editor_set_msg(e, MSG_TTL_MS, "%s",
                           tr("Hex digits here (0-9, a-f); Tab goes to the text column"));
            return 1;
        }
        changed(e);
        return 1;
    }
    return 1;                               /* nothing of the text's keys */
}

/* ---- the mouse ----------------------------------------------------------------------------- */

void editor_hex_press(Editor *e, Win *w, int x, int y, int shift)
{
    size_t off;
    int ascii;

    if (w != e->layout.active)
        editor_focus(e, w);
    hex_close(e->doc->hex);
    editor_hex_cell(w, x - w->x - win_gutter(w), y - w->y, &off, &ascii);
    hview(e)->hascii = ascii;
    moved(e, off, shift);
    if (!shift) {
        hview(e)->hanchor = off;
        hview(e)->hsel = 1;                 /* empty until a drag makes it a range */
    }
}

void editor_hex_drag(Editor *e, int x, int y)
{
    Win *w = e->layout.active;
    View *v = hview(e);
    int row = y - w->y, ascii;
    size_t off, per = (size_t)editor_hex_per_row(w), rows = win_rows(w);

    editor_hex_cell(w, x - w->x - win_gutter(w), row < 0 ? 0 : (size_t)row >= rows ?
                    (int)rows - 1 : row, &off, &ascii);
    /* past the edge: one row more, so the view follows */
    if (row < 0)
        off = off >= per ? off - per : 0;
    else if ((size_t)row >= rows)
        off += per;
    if (!v->hsel) {
        v->hsel = 1;
        v->hanchor = v->hoff;
    }
    v->hoff = off > hex_size(e->doc->hex) ? hex_size(e->doc->hex) : off;
    v->hlow = 0;
}

/* ---- saving and switching ------------------------------------------------------------------ */

int editor_hex_save(Editor *e, Doc *d, const char *target)
{
    char err[256];
    long n;

    n = hex_save(d->hex, target ? target : d->buf.path, err, sizeof err);
    if (n < 0) {
        editor_set_err(e, MSG_TTL_MS, tr("Save error: %s"), err);
        return -1;
    }
    if (target) {
        free(d->buf.path);
        d->buf.path = xstrdup(target);
    }
    d->buf.modified = 0;
    d->buf.is_new = 0;
    doc_accept_disk(d);
    editor_set_msg(e, MSG_TTL_MS, tr("%ld bytes written"), n);
    return 0;
}

/* The byte of the file where (y, x) of the text is, as it was read (BOM, line ends). */
static size_t text_offset(const Doc *d, size_t y, size_t x)
{
    const Buffer *b = &d->buf;
    size_t off = b->enc == ENC_UTF8_BOM ? 3 : b->enc >= ENC_UTF16LE ? 2 : 0, i;

    for (i = 0; i < y && i < b->nlines; i++)
        off += b->lines[i].len + (b->crlf ? 2 : 1);
    return off + x;
}

/* Before the other view, the changes are saved, or left (0: cancelled). */
static int settle(Editor *e, const char *question)
{
    int c;

    if (!e->doc->buf.modified)
        return 1;
    c = editor_ask(e, question, "sn");
    if (c == 's') {
        editor_cmd_save(e);
        return !e->doc->buf.modified;
    }
    return c == 'n';
}

Doc *editor_hex_switch(Editor *e, Doc *d, int hex)
{
    Doc *nd;
    View v;
    const View *dv;
    char err[256];
    size_t i, y = 0, x = 0;

    if (d->scratch || d->md || !d->buf.path || d->buf.is_new) {
        editor_set_err(e, MSG_TTL_MS, "%s", tr("Only a file on disk can be shown in hex: save it "
                                               "first"));
        return NULL;
    }
    editor_store_view(e);
    dv = d == e->doc ? &e->layout.active->view : &d->last;
    memset(&v, 0, sizeof v);
    nd = doc_new();
    if (hex) {
        size_t off = text_offset(d, dv->cy, dv->cx);

        if (doc_load_hex(nd, d->buf.path, HEX_MEM_MAX, err, sizeof err) < 0)
            goto fail;
        v.hoff = off < hex_size(nd->hex) ? off : hex_size(nd->hex);
    } else if (image_detect_file(d->buf.path) != IMG_NONE &&
               doc_load_image(nd, d->buf.path, err, sizeof err) == 0) {
        /* an image goes back to being one */
    } else {
        /* the line and the byte of the cursor's byte */
        for (i = 0; i < dv->hoff; i++) {
            if (hex_get(d->hex, i) == '\n') {
                y++;
                x = 0;
            } else {
                x++;
            }
        }
        if (doc_load(nd, d->buf.path, err, sizeof err) < 0)
            goto fail;
        v.cy = y < nd->buf.nlines ? y : nd->buf.nlines - 1;
        {
            const Line *l = &nd->buf.lines[v.cy];

            if (y >= nd->buf.nlines || x > l->len)
                x = l->len;
            while (x > 0 && x < l->len && (l->s[x] & 0xC0) == 0x80)
                x--;
            v.cx = x;
        }
    }
    editor_doc_ready(e, nd);
    editor_swap_doc(e, d, nd, &v);
    if (hex && nd->hex->big)
        editor_set_msg(e, MSG_TTL_MS, tr("Hex: the file is larger than %zu MB, read-only"),
                       HEX_MEM_MAX >> 20);
    else if (hex)
        editor_set_msg(e, MSG_TTL_MS, tr("Hex: %zu bytes (Tab: hex or text column, Ins: insert "
                                         "or overwrite)"), hex_size(nd->hex));
    return nd;

fail:
    editor_set_err(e, MSG_TTL_MS, tr("Cannot read the file: %s"), err);
    doc_free(nd);
    return NULL;
}

void editor_cmd_hex(Editor *e)
{
    int hex = e->doc->hex == NULL;

    if (hex && (e->doc->scratch || e->doc->md || !e->doc->buf.path || e->doc->buf.is_new)) {
        editor_set_err(e, MSG_TTL_MS, "%s", tr("Only a file on disk can be shown in hex: save it "
                                               "first"));
        return;
    }
    if (!settle(e, hex ? tr("Save the changes before the hex view? (y = yes, n = discard them, "
                            "Esc = cancel)")
                       : tr("Save the changes before the text view? (y = yes, n = discard them, "
                            "Esc = cancel)")))
        return;
    editor_hex_switch(e, e->doc, hex);
}

/* ---- comparing two files ------------------------------------------------------------------- */

#define CMP_CHUNK 65536

/* The first offset from "from" where a and b differ (back: the last before it, at the start of
 * its run) beyond the end of one of them included; (size_t)-1 when none. */
static size_t diff_from(HexBuf *a, HexBuf *b, size_t from, int back)
{
    size_t sa = hex_size(a), sb = hex_size(b), n = sa > sb ? sa : sb, i;
    unsigned char *ca, *cb;
    size_t res = (size_t)-1;

    if (back) {
        /* back over the equal bytes before from, then to the start of that run */
        for (i = from; i > 0; i--)
            if (hex_get(a, i - 1) != hex_get(b, i - 1))
                break;
        if (i == 0)
            return (size_t)-1;
        while (i > 1 && hex_get(a, i - 2) != hex_get(b, i - 2))
            i--;
        return i - 1;
    }
    ca = xmalloc(CMP_CHUNK);
    cb = xmalloc(CMP_CHUNK);
    for (i = from; i < n && res == (size_t)-1; i += CMP_CHUNK) {
        size_t la = hex_read(a, i, ca, CMP_CHUNK), lb = hex_read(b, i, cb, CMP_CHUNK), k;
        size_t m = la > lb ? la : lb;

        if (la == lb && memcmp(ca, cb, la) == 0)
            continue;
        for (k = 0; k < m; k++)
            if (k >= la || k >= lb || ca[k] != cb[k]) {
                res = i + k;
                break;
            }
    }
    free(ca);
    free(cb);
    return res;
}

/* The runs of differing bytes and their bytes; with out, each run as a line of the list (at most
 * max lines). */
static void diff_count(HexBuf *a, HexBuf *b, size_t *runs, size_t *bytes, SBuf *out, size_t max)
{
    size_t sa = hex_size(a), sb = hex_size(b), n = sa > sb ? sa : sb, i, k, start = 0;
    unsigned char *ca = xmalloc(CMP_CHUNK), *cb = xmalloc(CMP_CHUNK);
    int in = 0;

    *runs = *bytes = 0;
    for (i = 0; i <= n; i += CMP_CHUNK) {
        size_t la = hex_read(a, i, ca, CMP_CHUNK), lb = hex_read(b, i, cb, CMP_CHUNK);
        size_t m = i + CMP_CHUNK <= n ? CMP_CHUNK : n - i;

        if (!in && la == lb && la == m && memcmp(ca, cb, la) == 0)
            continue;
        for (k = 0; k <= m; k++) {
            int d = k < m && (k >= la || k >= lb || ca[k] != cb[k]);

            if (k == m && i + m < n)
                break;                      /* the run goes on in the next chunk */
            if (d && !in) {
                in = 1;
                start = i + k;
            } else if (!d && in) {
                size_t end = i + k, j;

                in = 0;
                (*runs)++;
                *bytes += end - start;
                if (out && *runs <= max) {
                    sbuf_addf(out, "0x%08zX  %6zu  ", start, end - start);
                    for (j = start; j < end && j < start + 8; j++)
                        sbuf_addf(out, hex_get(a, j) < 0 ? "-- " : "%02x ", hex_get(a, j));
                    sbuf_adds(out, end - start > 8 ? "… " : "");
                    sbuf_adds(out, "| ");
                    for (j = start; j < end && j < start + 8; j++)
                        sbuf_addf(out, hex_get(b, j) < 0 ? "-- " : "%02x ", hex_get(b, j));
                    sbuf_adds(out, end - start > 8 ? "…\n" : "\n");
                }
            }
        }
        if (i + CMP_CHUNK > n)
            break;
    }
    free(ca);
    free(cb);
}

static void next_diff(Editor *e, int fwd)
{
    HexCmp *c = &e->hcmp;
    View *v = hview(e);
    size_t at;

    if (fwd) {
        /* past the run the cursor is in */
        size_t from = v->hoff;

        size_t sa = hex_size(c->a->hex), sb = hex_size(c->b->hex), end = sa > sb ? sa : sb;

        while (from < end && hex_get(c->a->hex, from) != hex_get(c->b->hex, from))
            from++;
        at = diff_from(c->a->hex, c->b->hex, from, 0);
    } else {
        size_t from = v->hoff;

        while (from > 0 && hex_get(c->a->hex, from - 1) != hex_get(c->b->hex, from - 1))
            from--;
        at = diff_from(c->a->hex, c->b->hex, from, 1);
    }
    if (at == (size_t)-1) {
        editor_set_msg(e, MSG_TTL_MS, "%s", fwd ? tr("No more differences after this one")
                                                : tr("No more differences before this one"));
        return;
    }
    moved(e, at, 0);
    editor_set_msg(e, MSG_TTL_MS, tr("Difference at 0x%zX (%zu)"), at, at);
}

void editor_hex_forget(Editor *e, const Doc *d)
{
    if (d == e->hcmp.a || d == e->hcmp.b)
        memset(&e->hcmp, 0, sizeof e->hcmp);
}

int editor_hex_differs(const Editor *e, const Doc *d, size_t off)
{
    const Doc *o = d == e->hcmp.a ? e->hcmp.b : d == e->hcmp.b ? e->hcmp.a : NULL;

    return o && o->hex && hex_get(o->hex, off) != hex_get(d->hex, off);
}

void editor_hex_frame(Editor *e)
{
    HexCmp *c = &e->hcmp;
    Win *w[64];
    size_t n, k;
    const View *av;
    const Doc *other;

    if (!c->a)
        return;
    if (!c->counted || c->ga != c->a->hex->gen || c->gb != c->b->hex->gen) {
        diff_count(c->a->hex, c->b->hex, &c->nranges, &c->nbytes, NULL, 0);
        c->ga = c->a->hex->gen;
        c->gb = c->b->hex->gen;
        c->counted = 1;
    }
    /* the panes of the other file follow the active one, at the same bytes */
    if (e->doc != c->a && e->doc != c->b)
        return;
    other = e->doc == c->a ? c->b : c->a;
    av = &e->layout.active->view;
    n = layout_wins(&e->layout, w, 64);
    for (k = 0; k < n && k < 64; k++)
        if (w[k]->doc == other) {
            w[k]->view.hoff = av->hoff;
            w[k]->view.htop = av->htop;
            w[k]->view.hsel = 0;
            w[k]->view.hlow = 0;
        }
}

int editor_hex_compare(Editor *e, Doc *a, Doc *b)
{
    Win *w[64], *wa = NULL, *wb = NULL;
    size_t n, k;

    if (!a->hex || !b->hex || a == b)
        return -1;
    editor_store_view(e);
    n = layout_wins(&e->layout, w, 64);
    for (k = 0; k < n && k < 64; k++) {
        if (w[k]->doc == a && !wa)
            wa = w[k];
        else if (w[k]->doc == b && !wb)
            wb = w[k];
    }
    if (!wa) {
        editor_activate(e, a);
        wa = e->layout.active;
    }
    if (!wb) {
        /* b beside a, in a pane of its own */
        editor_focus(e, wa);
        if (editor_split_at(e, 1, 50) < 0) {
            editor_set_err(e, MSG_TTL_MS, "%s", tr("The window is too small for two panes"));
            return -1;
        }
        editor_activate(e, b);
        wb = e->layout.active;
    }
    editor_focus(e, wa);
    editor_relayout(e);
    memset(&e->hcmp, 0, sizeof e->hcmp);
    e->hcmp.a = a;
    e->hcmp.b = b;
    editor_hex_frame(e);
    editor_set_msg(e, MSG_TTL_MS, tr("%zu differences, %zu bytes (F8: the next one)"),
                   e->hcmp.nranges, e->hcmp.nbytes);
    (void)wb;
    return 0;
}

Doc *editor_hex_open(Editor *e, const char *path, int show, char *err, size_t n)
{
    size_t i;
    Doc *d;

    for (i = 0; i < e->ndocs; i++) {
        d = e->docs[i];
        if (!d->buf.path || d->scratch || strcmp(d->buf.path, path) != 0)
            continue;
        if (!d->hex && d->buf.modified) {
            snprintf(err, n, "%s", tr("it has unsaved changes: save it first"));
            return NULL;
        }
        if (!d->hex && !(d = editor_hex_switch(e, d, 1))) {
            snprintf(err, n, "%s", e->msg);
            return NULL;
        }
        if (show)
            editor_activate(e, d);
        return d;
    }
    d = doc_new();
    if (doc_load_hex(d, path, HEX_MEM_MAX, err, n) < 0) {
        doc_free(d);
        return NULL;
    }
    editor_doc_ready(e, d);
    editor_add_doc(e, d, show);
    return d;
}

void editor_cmd_hex_compare(Editor *e)
{
    char init[1024] = "", name[1024], err[256];
    Doc *a, *b;
    size_t i;

    if (!e->doc->hex) {
        editor_cmd_hex(e);
        if (!e->doc->hex)
            return;
    }
    a = e->doc;
    /* another file open in hex is the likely one */
    for (i = 0; i < e->ndocs; i++)
        if (e->docs[i] != a && e->docs[i]->hex && e->docs[i]->buf.path) {
            snprintf(init, sizeof init, "%s", e->docs[i]->buf.path);
            break;
        }
    if (editor_prompt(e, tr("Compare with: "), init, name, sizeof name) == 0)
        return;
    if (a->buf.path && strcmp(name, a->buf.path) == 0) {
        editor_set_err(e, MSG_TTL_MS, "%s", tr("That is the same file"));
        return;
    }
    if (!(b = editor_hex_open(e, name, 0, err, sizeof err))) {
        editor_set_err(e, MSG_TTL_MS, "%s: %s", name, err);
        return;
    }
    /* the active document may have been swapped meanwhile: a is still the one shown */
    for (i = 0; i < e->ndocs; i++)
        if (e->docs[i] == a)
            break;
    if (i == e->ndocs)
        return;
    editor_hex_compare(e, a, b);
}

void editor_cmd_hex_compare_list(Editor *e)
{
    HexCmp *c = &e->hcmp;
    SBuf t = SBUF_INIT;
    size_t runs, bytes, y = 0, x = 0, i;
    char title[300];
    Doc *d = NULL;

    if (!c->a) {
        editor_set_err(e, MSG_TTL_MS, "%s", tr("No comparison: «Compare with…» first"));
        return;
    }
    {
        SBuf l = SBUF_INIT;

        diff_count(c->a->hex, c->b->hex, &runs, &bytes, &l, 10000);
        /* the count on top: the pane may be too low for the end */
        sbuf_addf(&t, tr("%s  |  %s: %zu differences, %zu bytes\n"), doc_base_name(c->a),
                  doc_base_name(c->b), runs, bytes);
        sbuf_adds(&t, tr("offset       bytes  first bytes\n"));
        if (l.len)
            sbuf_add(&t, l.p, l.len);
        sbuf_free(&l);
    }
    if (runs > 10000)
        sbuf_addf(&t, tr("… and %zu more\n"), runs - 10000);
    for (i = 0; i < e->ndocs; i++)
        if (e->docs[i]->hexlist)
            d = e->docs[i];
    if (!d) {
        d = doc_new();
        d->scratch = 1;
        d->readonly = 1;
        d->hexlist = 1;
        editor_add_doc(e, d, 0);
    }
    free(d->title);
    snprintf(title, sizeof title, "[%s] %s", tr("Compare"), doc_base_name(c->a));
    d->title = xstrdup(title);
    if (d->buf.nlines > 1 || d->buf.lines[0].len > 0)
        buf_delete_range(&d->buf, 0, 0, d->buf.nlines - 1, d->buf.lines[d->buf.nlines - 1].len);
    buf_insert_text(&d->buf, &y, &x, t.p, t.len);
    sbuf_free(&t);
    undo_free(&d->buf.undo);
    d->buf.modified = 0;
    /* in a pane below the active one, or where it is shown already */
    {
        Win *w[64];
        size_t n = layout_wins(&e->layout, w, 64), k;

        for (k = 0; k < n && k < 64; k++)
            if (w[k]->doc == d) {
                editor_focus(e, w[k]);
                return;
            }
    }
    editor_split_at(e, 0, 65);              /* no room: in this pane */
    editor_activate(e, d);
    editor_relayout(e);
}

int editor_hex_list_enter(Editor *e)
{
    const Line *l = &e->buf->lines[e->cy];
    char s[32];
    size_t off;
    Win *w[64];
    size_t n, k;

    if (l->len < 3 || l->s[0] != '0' || l->s[1] != 'x')
        return 1;
    snprintf(s, sizeof s, "%.*s", (int)(l->len < 20 ? l->len : 20), l->s);
    off = (size_t)strtoull(s + 2, NULL, 16);
    if (!e->hcmp.a) {
        editor_set_err(e, MSG_TTL_MS, "%s", tr("The comparison has ended"));
        return 1;
    }
    n = layout_wins(&e->layout, w, 64);
    for (k = 0; k < n && k < 64; k++)
        if (w[k]->doc == e->hcmp.a)
            break;
    if (k < n && k < 64)
        editor_focus(e, w[k]);
    else
        editor_activate(e, e->hcmp.a);
    moved(e, off, 0);
    return 1;
}

/* ---- xted --cat --hex, --view --hex --------------------------------------------------------- */

/* A byte in the colour of its kind: dim NUL, the number colour for the others not printable. */
static void print_byte(SBuf *o, const Editor *e, int styled, int c, const char *t, size_t n)
{
    int kind = c == 0 ? 1 : c < 0x20 || c >= 0x7f ? 2 : 0;

    if (styled && kind == 1)
        sbuf_adds(o, "\x1b[2m");
    else if (styled && kind == 2)
        theme_fg(o, e->color_depth, e->theme->cls[SC_NUMBER]);
    sbuf_add(o, t, n);
    if (styled && kind == 1)
        sbuf_adds(o, "\x1b[22m");
    else if (styled && kind == 2)
        sbuf_adds(o, "\x1b[39m");
}

void editor_hex_print(const Editor *e, Doc *d, int styled, FILE *f)
{
    HexBuf *h = d->hex;
    size_t size = hex_size(h), off, n, i;
    unsigned char b[16];
    char t[32];
    SBuf o = SBUF_INIT;

    for (off = 0; off < size; off += 16) {
        n = hex_read(h, off, b, 16);
        snprintf(t, sizeof t, "%08zx", off);
        sbuf_adds(&o, styled ? "\x1b[2m" : "");
        sbuf_adds(&o, t);
        sbuf_adds(&o, styled ? "\x1b[22m  " : "  ");
        for (i = 0; i < 16; i++) {
            if (i < n) {
                snprintf(t, sizeof t, "%02x", b[i]);
                print_byte(&o, e, styled, b[i], t, 2);
                sbuf_adds(&o, " ");
            } else {
                sbuf_adds(&o, "   ");
            }
            if (i == 7)
                sbuf_adds(&o, " ");
        }
        sbuf_adds(&o, " |");
        for (i = 0; i < n; i++) {
            t[0] = b[i] >= 0x20 && b[i] < 0x7f ? (char)b[i] : '.';
            print_byte(&o, e, styled, b[i], t, 1);
        }
        sbuf_adds(&o, "|\n");
        if (o.len >= 65536) {
            fwrite(o.p, 1, o.len, f);
            o.len = 0;
        }
    }
    snprintf(t, sizeof t, "%08zx\n", size);
    sbuf_adds(&o, t);
    fwrite(o.p, 1, o.len, f);
    sbuf_free(&o);
}

/* ---- xted --view --hex ---------------------------------------------------------------------- */

Doc *editor_hex_load(Editor *e, const char *arg, char *err, size_t n)
{
    Doc *d = doc_new();

    (void)e;
    if (strcmp(arg, "-") == 0) {
        d->hex = xmalloc(sizeof *d->hex);
        hex_init(d->hex);
        if (hex_load_fd(d->hex, 0, HEX_MEM_MAX, err, n) < 0) {
            doc_free(d);
            return NULL;
        }
    } else if (doc_load_hex(d, arg, HEX_MEM_MAX, err, n) < 0) {
        doc_free(d);
        return NULL;
    }
    d->readonly = 1;
    return d;
}

int editor_hex_viewer_key(Editor *e, Key k)
{
    static const char *const ok[] = {
        "find", "find_next", "find_prev", "copy", "goto_line", "select_all", "file_start",
        "file_end", "line_start", "line_end", "select_home", "select_end"
    };
    int cmd = keymap_find(&e->km, k);
    size_t i;

    if (cmd >= 0 && strcmp(commands[cmd].id, "quit") == 0) {
        e->quit = 1;
        return 1;
    }
    for (i = 0; cmd >= 0 && i < sizeof ok / sizeof ok[0]; i++)
        if (strcmp(commands[cmd].id, ok[i]) == 0)
            return editor_hex_key(e, k);
    if (k.code == ' ' && !k.mods) {
        k.code = KEY_PGDN;
        return editor_hex_key(e, k);
    }
    switch (k.code) {
    case KEY_UP: case KEY_DOWN: case KEY_LEFT: case KEY_RIGHT: case KEY_PGUP: case KEY_PGDN:
    case KEY_HOME: case KEY_END: case KEY_TAB: case KEY_ESC:
        return editor_hex_key(e, k);
    default:
        return 1;
    }
}
