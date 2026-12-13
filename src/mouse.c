#include "mouse.h"
#include "complete.h"
#include "cursors.h"
#include "edit.h"
#include "find.h"
#include "fold.h"
#include "menu.h"
#include "render.h"
#include "run.h"
#include "utf8.h"
#include "util.h"
#include "wrap.h"

#include <string.h>
#include <time.h>

#define MULTI_CLICK_MS 400
#define WHEEL_LINES 3

/* The line shown on row `row` of a pane; below the text, the last visible line. */
static size_t line_at_row(const Buffer *b, const View *v, size_t row)
{
    size_t y = fold_nth(b, v->rowoff, row);

    return y < b->nlines ? y : fold_head(b, b->nlines - 1);
}

void mouse_locate(Editor *e, int x, int y, MouseHit *h)
{
    Win *w;
    int row, rel;

    memset(h, 0, sizeof *h);
    h->kind = MH_NONE;
    editor_store_view(e);

    if (e->picker.on) {
        int top = e->rows - EDITOR_BOTTOM(e) - render_picker_height(e);

        if (y >= top && y < e->rows - EDITOR_BOTTOM(e)) {
            h->kind = MH_PICKER;
            h->index = (size_t)(y - top);
        }
        return;
    }
    if (y < 0 || y >= e->rows - EDITOR_BOTTOM(e) || x < 0 || x >= e->cols)
        return;
    if (y == e->menu_y)
        return;
    if (y == e->tab_y) {
        size_t t = render_tab_at(e, x);

        if (t != (size_t)-1) {
            h->kind = MH_TAB;
            h->index = t;
        }
        return;
    }
    if (e->sidebar_w > 0 && x < e->sidebar_w) {
        h->kind = MH_SIDEBAR;
        h->index = e->tree.top + (size_t)(y - e->text_y);
        return;
    }
    if (e->sidebar_w > 0 && x == e->sidebar_w) {
        h->kind = MH_EDGE;
        return;
    }
    w = layout_at(&e->layout, x, y);
    if (!w) {
        Node *n = layout_border_at(&e->layout, x, y);

        if (n && n->vertical) {
            h->kind = MH_BORDER;
            h->node = n;
        }
        return;
    }
    h->win = w;
    row = y - w->y;
    if (row >= w->h - 1) {
        Node *n = layout_border_at(&e->layout, x, y);

        h->kind = MH_STATUS;
        h->node = n && !n->vertical ? n : NULL;
        return;
    }
    h->kind = MH_TEXT;
    rel = x - w->x - win_gutter(w);
    h->margin = x - w->x < win_numw(w);
    editor_cell(w, &w->view, (size_t)row, (size_t)(rel > 0 ? rel : 0), &h->y, &h->x);
}

/* Scrolls pane w by n lines (negative: up) without moving the focus; the cursor is pulled
 * back inside the window when it would be left outside. */
static void wheel(Editor *e, Win *w, int n)
{
    Buffer *b = &w->doc->buf;
    View *v = &w->view;
    size_t th = (size_t)(w->h > 1 ? w->h - 1 : 1), last;
    size_t maxoff = fold_back(b, fold_head(b, b->nlines - 1), th - 1);
    int active = w == e->layout.active, ww = win_wrap_w(w);

    if (ww > 0) {
        /* by rows of the screen; the cursor is pulled to the first or last row shown */
        int tabw = w->doc->tabw;
        VPos top, max, cur, bot;
        WrapSeg g;

        max.y = fold_head(b, b->nlines - 1);
        max.k = wrap_rows(&b->lines[max.y], ww, tabw) - 1;
        vpos_up(b, ww, tabw, &max, th - 1);
        top.y = v->rowoff;
        top.k = v->rowsub;
        if (n > 0) {
            vpos_down(b, ww, tabw, &top, (size_t)n);
            if (max.y < top.y || (max.y == top.y && max.k < top.k))
                top = max;
        } else {
            vpos_up(b, ww, tabw, &top, (size_t)-n);
        }
        v->rowoff = top.y;
        v->rowsub = top.k;
        bot = top;
        vpos_down(b, ww, tabw, &bot, th - 1);
        cur = vpos_of(b, ww, tabw, v->cy, v->cx);
        if (cur.y < top.y || (cur.y == top.y && cur.k < top.k))
            cur = top;
        else if (bot.y < cur.y || (bot.y == cur.y && bot.k < cur.k))
            cur = bot;
        else
            ww = -1;                /* the cursor stays where it is */
        if (ww > 0) {
            const Line *l = &b->lines[cur.y];

            wrap_nth(l, ww, tabw, cur.k, &g);
            v->cy = cur.y;
            v->cx = wrap_byte(l, tabw, &g, v->want_col);
        }
        if (active)
            editor_reload_view(e);
        return;
    }

    if (b->folded && v->rowoff < b->nlines)
        v->rowoff = fold_head(b, v->rowoff);
    if (n > 0) {
        v->rowoff = fold_advance(b, v->rowoff, (size_t)n);
        if (v->rowoff > maxoff)
            v->rowoff = maxoff;
    } else {
        v->rowoff = fold_back(b, v->rowoff, (size_t)-n);
    }
    last = fold_nth(b, v->rowoff, th - 1);
    if (last >= b->nlines)
        last = fold_head(b, b->nlines - 1);
    if (v->cy < v->rowoff || v->cy > last) {
        const Line *l;

        v->cy = v->cy < v->rowoff ? v->rowoff : last;
        l = &b->lines[v->cy];
        v->cx = utf8_byte_at_col(l->s, l->len, v->want_col, w->doc->tabw);
    }
    if (active)
        editor_reload_view(e);
}

/* Counts presses on the same cell in a row (1..3). */
static int count_press(Editor *e, const MouseEv *ev)
{
    MouseState *m = &e->mouse;
    long long now = mono_ms();
    int same = now - m->t <= MULTI_CLICK_MS && ev->x == m->x && ev->y == m->y;

    m->n = same ? m->n % 3 + 1 : 1;
    m->t = now;
    m->x = ev->x;
    m->y = ev->y;
    return m->n;
}

static void start_border(Editor *e, const MouseEv *ev, Node *n)
{
    e->mouse.drag = DRAG_NONE;
    if (count_press(e, ev) == 2) {
        n->frac = 500;
        layout_refresh(&e->layout);
        return;
    }
    e->mouse.drag = DRAG_BORDER;
    e->mouse.node = n;
}

/* The pointer is where the border should go: the first half gets the cells before it. */
static void drag_border(Editor *e, const MouseEv *ev)
{
    Node *n = e->mouse.node;

    layout_set_size(n, n->vertical ? ev->x - n->x : ev->y - n->y + 1);
    layout_refresh(&e->layout);
}

static void drag_sidebar(Editor *e, const MouseEv *ev)
{
    int w = ev->x < 10 ? 10 : ev->x > e->cols / 2 ? e->cols / 2 : ev->x;

    if (w == e->sidebar_cols)
        return;
    e->sidebar_cols = w;
    editor_relayout(e);
}

static void settle(Editor *e)
{
    e->want_col = editor_cursor_col(e);
    e->paste_valid = 0;
    e->snip.on = 0;
    complete_close(&e->comp);
}

/* Whole lines from line a to line b (either way): the anchor stays on a's side. */
static void select_lines(Editor *e, size_t a, size_t b)
{
    const Buffer *buf = e->buf;
    size_t lo = a < b ? a : b, hi = a < b ? b : a, ey, ex;

    /* the end of the last line: the start of the next one, or the end of the text */
    if (hi + 1 < buf->nlines) {
        ey = hi + 1;
        ex = 0;
    } else {
        ey = hi;
        ex = buf->lines[hi].len;
    }
    e->sel_on = 1;
    if (b >= a) {
        e->ay = lo;
        e->ax = 0;
        e->cy = ey;
        e->cx = ex;
    } else {
        e->ay = ey;
        e->ax = ex;
        e->cy = lo;
        e->cx = 0;
    }
    e->want_col = editor_cursor_col(e);
}

static void press_text(Editor *e, const MouseEv *ev, const MouseHit *h)
{
    MouseState *m = &e->mouse;

    count_press(e, ev);
    m->drag = DRAG_NONE;

    if (h->win != e->layout.active)
        editor_focus(e, h->win);
    e->sidebar_focus = 0;

    if (ev->mods & MOD_ALT) {
        cur_add_at(e, h->y, h->x);
        settle(e);
        return;
    }
    cur_clear(e);
    buf_undo_close(e->buf);
    if ((ev->mods & MOD_CTRL) && !h->margin) {
        /* Ctrl+click: the definition of the name clicked, like F12 */
        e->sel_on = 0;
        e->cy = h->y;
        e->cx = h->x;
        settle(e);
        m->n = 0;
        find_tag(e);
        return;
    }
    /* the line numbers: the line (from the anchor's line with Shift), more dragging */
    if (h->margin) {
        m->line0 = (ev->mods & MOD_SHIFT) && e->sel_on ? e->ay : h->y;
        select_lines(e, m->line0, h->y);
        m->drag = DRAG_LINES;
        settle(e);
        return;
    }
    if (ev->mods & MOD_SHIFT) {
        if (!e->sel_on) {
            e->ay = e->cy;
            e->ax = e->cx;
        }
        e->sel_on = 1;
    } else {
        e->sel_on = 0;
    }
    e->cy = h->y;
    e->cx = h->x;
    if (!(ev->mods & MOD_SHIFT)) {
        e->ay = e->cy;
        e->ax = e->cx;
    }
    if (m->n == 2 && ((e->doc == e->run.out && run_enter(e)) || editor_diff_enter(e))) {
        m->n = 0;
        return;
    }
    if (m->n == 2)
        edit_select_word(e);
    else if (m->n == 3)
        edit_select_line(e);
    else
        m->drag = DRAG_TEXT;
    settle(e);
}

/* Extends the selection of the active pane to the cell under the pointer; a pointer outside
 * the pane moves one line (or column) past its edge, so the view follows. */
static void drag_to(Editor *e, const MouseEv *ev)
{
    Win *w = e->layout.active;
    const Buffer *b = e->buf;
    size_t th = (size_t)(w->h > 1 ? w->h - 1 : 1), y, col;
    int row = ev->y - w->y, rel = ev->x - w->x - win_gutter(w);

    if (win_wrap_w(w) > 0) {
        /* one row past the edge, so the view follows */
        size_t x;

        if (row < 0) {
            VPos p;
            WrapSeg g;
            const Line *l;

            p.y = e->rowoff;
            p.k = e->rowsub;
            vpos_up(b, win_wrap_w(w), e->tabw, &p, 1);
            l = &b->lines[p.y];
            wrap_nth(l, win_wrap_w(w), e->tabw, p.k, &g);
            y = p.y;
            x = wrap_byte(l, e->tabw, &g, (size_t)(rel > 0 ? rel : 0));
        } else {
            editor_cell(w, &w->view, (size_t)row < th ? (size_t)row : th,
                        (size_t)(rel > 0 ? rel : 0), &y, &x);
        }
        if (e->mouse.drag == DRAG_LINES) {
            select_lines(e, e->mouse.line0, y);
            return;
        }
        e->sel_on = 1;
        e->cy = y;
        e->cx = x;
        e->want_col = editor_cursor_col(e);
        return;
    }
    if (row < 0) {
        y = fold_prev(b, e->rowoff);
    } else if ((size_t)row >= th) {
        y = fold_nth(b, e->rowoff, th - 1);
        y = y < b->nlines ? fold_next(b, y) : fold_head(b, b->nlines - 1);
    } else {
        y = line_at_row(b, &w->view, (size_t)row);
    }
    if (rel < 0)
        col = e->coloff > 0 ? e->coloff - 1 : 0;
    else
        col = e->coloff + (size_t)rel;
    if (e->mouse.drag == DRAG_LINES) {
        select_lines(e, e->mouse.line0, y);
        return;
    }
    e->sel_on = 1;
    e->cy = y;
    e->cx = utf8_byte_at_col(b->lines[y].s, b->lines[y].len, col, e->tabw);
    e->want_col = editor_cursor_col(e);
}

static void press_left(Editor *e, const MouseEv *ev, const MouseHit *h)
{
    Key enter = { KEY_ENTER, 0 };

    switch (h->kind) {
    case MH_PICKER: {
        Picker *p = &e->picker;
        size_t pos = p->top + h->index - 1;

        if (h->index > 0 && pos < p->nshown && !picker_is_head(p, pos)) {
            p->sel = pos;
            editor_key(e, enter);
        }
        break;
    }
    case MH_TAB:
        if (h->index < e->ndocs) {
            e->sidebar_focus = 0;
            editor_activate(e, e->docs[h->index]);
        }
        break;
    case MH_SIDEBAR:
        if (e->tree_ready && h->index < e->tree.n) {
            e->tree.sel = h->index;
            e->sidebar_focus = 1;
            editor_key(e, enter);
        }
        break;
    case MH_STATUS:
        if (h->win != e->layout.active)
            editor_focus(e, h->win);
        e->sidebar_focus = 0;
        if (render_status_at(h->win, ev->x)) {
            Key k;

            k.code = KEY_CMD;
            k.mods = command_by_id(render_status_at(h->win, ev->x) == STATUS_ENC ?
                                   "save_encoding" : "check_updates");
            editor_key(e, k);
        } else if (h->node) {
            start_border(e, ev, h->node);
        }
        break;
    case MH_BORDER:
        start_border(e, ev, h->node);
        break;
    case MH_EDGE:
        e->mouse.drag = DRAG_SIDEBAR;
        break;
    case MH_TEXT:
        if (h->win->doc->img) {
            editor_img_press(e, h->win, ev->x, ev->y);
            e->sidebar_focus = 0;
            e->mouse.drag = DRAG_TEXT;
            break;
        }
        if (h->win->doc->hex) {
            count_press(e, ev);
            editor_hex_press(e, h->win, ev->x, ev->y, (ev->mods & MOD_SHIFT) != 0);
            e->sidebar_focus = 0;
            e->mouse.drag = DRAG_TEXT;
            break;
        }
        press_text(e, ev, h);
        break;
    case MH_NONE:
        break;
    }
}

void mouse_event(Editor *e, const MouseEv *ev)
{
    MouseHit h;

    if (!e->mouse_on || e->prompt_on || e->find.mode != FIND_OFF)
        return;
    if (e->ted) {
        editor_ted_mouse(e, ev);            /* the theme editor keeps the clicks while open */
        return;
    }
    if (menu_mouse(e, ev))
        return;
    if (ev->kind == MOUSE_RELEASE) {
        e->mouse.drag = DRAG_NONE;
        return;
    }
    if (ev->kind == MOUSE_DRAG) {
        if (e->picker.on)
            return;
        if (e->mouse.drag == DRAG_TEXT && e->doc->img)
            editor_img_drag(e, ev->x, ev->y);
        else if (e->mouse.drag == DRAG_TEXT && e->doc->hex)
            editor_hex_drag(e, ev->x, ev->y);
        else if (e->mouse.drag == DRAG_TEXT || e->mouse.drag == DRAG_LINES)
            drag_to(e, ev);
        else if (e->mouse.drag == DRAG_BORDER)
            drag_border(e, ev);
        else if (e->mouse.drag == DRAG_SIDEBAR)
            drag_sidebar(e, ev);
        return;
    }
    mouse_locate(e, ev->x, ev->y, &h);

    if (ev->kind == MOUSE_WHEEL_UP || ev->kind == MOUSE_WHEEL_DOWN) {
        int n = ev->kind == MOUSE_WHEEL_UP ? -WHEEL_LINES : WHEEL_LINES;

        if (h.kind == MH_PICKER || e->picker.on) {
            picker_move(&e->picker, n);
        } else if (h.kind == MH_SIDEBAR && e->tree_ready && e->tree.n > 0) {
            Tree *t = &e->tree;

            if (n < 0)
                t->sel = t->sel > (size_t)-n ? t->sel + (size_t)n : 0;
            else
                t->sel = t->sel + (size_t)n < t->n ? t->sel + (size_t)n : t->n - 1;
        } else if ((h.kind == MH_TEXT || h.kind == MH_STATUS) && h.win->doc->img) {
            editor_img_wheel(h.win, n);
        } else if ((h.kind == MH_TEXT || h.kind == MH_STATUS) && h.win->doc->hex) {
            editor_hex_wheel(h.win, n);
        } else if (h.kind == MH_TEXT || h.kind == MH_STATUS) {
            wheel(e, h.win, n);
        }
        return;
    }
    if (ev->button == 0) {
        press_left(e, ev, &h);
    } else if (ev->button == 1 && h.kind == MH_TAB && h.index < e->ndocs) {
        editor_activate(e, e->docs[h.index]);
        editor_cmd_close_buffer(e);
    }
}
