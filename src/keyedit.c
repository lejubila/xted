/* The editor of the shortcuts: the list of the commands with their keys, the key pressed that
 * replaces or joins them, the questions about a key already in use, the test of a key; every
 * change is written at once in [keys] of the user's configuration, as the differences from the
 * default keys. */
#include "cfgsave.h"
#include "commands.h"
#include "editor.h"
#include "i18n.h"
#include "keymap.h"
#include "picker.h"
#include "utf8.h"
#include "util.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define TEST_ITEM ((size_t)-1)          /* e->pal of the item that tests a key */

static void label(Key k, char *out, size_t n)
{
    key_format(k, 1, out, n);
}

/* The keys of the command differ from its default ones. */
static int changed(const Editor *e, const Keymap *def, int cmd)
{
    size_t i;
    Key a, b;

    for (i = 0;; i++) {
        int ha = keymap_nth(&e->km, cmd, i, &a), hb = keymap_nth(def, cmd, i, &b);

        if (!ha || !hb)
            return ha != hb;
        if (a.code != b.code || a.mods != b.mods)
            return 1;
    }
}

/* Opens the list with query, on command sel (or on the first item). */
static void keys_open(Editor *e, const char *query, size_t sel)
{
    Keymap def;
    size_t i, k = 0;
    int g, last = -1;
    char item[300], keys[100];

    keymap_init(&def);
    picker_open(&e->picker, tr("Shortcuts"));
    e->picker_kind = PK_KEYS;
    free(e->pal);
    e->pal = xmalloc((ncommands + G_COUNT + 1) * sizeof *e->pal);
    e->pal_w1 = e->pal_w2 = 0;
    e->pal_w3 = (int)utf8_cols(tr("changed"), strlen(tr("changed")), strlen(tr("changed")), 0);
    for (i = 0; i < ncommands; i++) {
        const char *nm = tr(commands[i].name);
        int w = (int)utf8_cols(nm, strlen(nm), strlen(nm), 0);

        keymap_label(&e->km, (int)i, keys, sizeof keys);
        if (w > e->pal_w1)
            e->pal_w1 = w;
        if ((int)strlen(keys) > e->pal_w2)
            e->pal_w2 = (int)strlen(keys);
    }
    snprintf(item, sizeof item, " %s%s\x1f\x1f", e->glyphs == GLYPHS_ASCII ? "> " : "\xe2\x96\xb6 ",
             tr("Test a key…"));
    picker_add(&e->picker, item);
    e->pal[k++] = TEST_ITEM;
    for (i = 0; i < ncommands; i++) {
        g = commands[i].group;
        if (g != last) {
            snprintf(item, sizeof item, "%c%s", PICKER_HEAD, tr(command_groups[g]));
            picker_add(&e->picker, item);
            e->pal[k++] = TEST_ITEM;
            last = g;
        }
        keymap_label(&e->km, (int)i, keys, sizeof keys);
        snprintf(item, sizeof item, " %s\x1f%s\x1f%s", tr(commands[i].name), keys,
                 changed(e, &def, (int)i) ? tr("changed") : "");
        picker_add(&e->picker, item);
        e->pal[k++] = i;
    }
    keymap_free(&def);
    snprintf(e->picker.query, sizeof e->picker.query, "%s", query);
    e->picker.qlen = strlen(e->picker.query);
    picker_filter(&e->picker);
    if (sel == TEST_ITEM)
        return;
    for (i = 0; i < k; i++)
        if (e->pal[i] == sel && e->picker.items[i][0] != PICKER_HEAD) {
            picker_select_item(&e->picker, i);
            if (e->picker.sel > PICKER_ROWS / 2) {
                size_t top = e->picker.sel - PICKER_ROWS / 2;

                if (top + PICKER_ROWS > e->picker.nshown)
                    top = e->picker.nshown > PICKER_ROWS ? e->picker.nshown - PICKER_ROWS : 0;
                e->picker.top = top;
            }
            break;
        }
}

void editor_cmd_keys(Editor *e)
{
    keys_open(e, "", TEST_ITEM);
}

/* The list again, as it was, with the keys as they are now. */
static void keys_reopen(Editor *e, size_t cmd)
{
    char query[PICKER_QMAX];

    snprintf(query, sizeof query, "%s", e->picker.query);
    keys_open(e, query, cmd);
}

static int drop_key(const char *key, void *ctx)
{
    char err[160];
    Key k;

    (void)ctx;
    return key_parse(key, &k, err, sizeof err) == 0;
}

/* Writes in [keys] of the user's configuration the keys that differ from the default ones. */
static int keys_save(Editor *e)
{
    Keymap def;
    CfgPair *p;
    char (*spec)[48], file[4096], err[300];
    size_t i, n = 0;
    int r;

    if (!e->cfgdir) {
        editor_set_err(e, MSG_TTL_MS, "%s", tr("No configuration folder (HOME is not set)"));
        return -1;
    }
    keymap_init(&def);
    p = xmalloc((e->km.n + 1) * sizeof *p);
    spec = xmalloc((e->km.n + 1) * sizeof *spec);
    for (i = 0; i < e->km.n; i++) {
        const Bind *b = &e->km.b[i];

        if (b->cmd == keymap_find(&def, b->key))
            continue;
        key_format(b->key, 0, spec[n], sizeof spec[n]);
        p[n].key = spec[n];
        p[n].value = b->cmd >= 0 ? commands[b->cmd].id : "none";
        n++;
    }
    keymap_free(&def);
    snprintf(file, sizeof file, "%s/config", e->cfgdir);
    r = cfgsave_replace(file, "keys", drop_key, NULL, p, n, err, sizeof err);
    if (r < 0)
        editor_set_err(e, MSG_TTL_MS, "%s", err);
    free(p);
    free(spec);
    return r;
}

/* Takes every key away from cmd. */
static void unbind_all(Editor *e, int cmd)
{
    Key k;

    while (keymap_first(&e->km, cmd, &k))
        keymap_bind(&e->km, k, -1);
}

static void say_keys(Editor *e, int cmd)
{
    char keys[100];

    keymap_label(&e->km, cmd, keys, sizeof keys);
    editor_set_msg(e, MSG_TTL_MS, tr("«%s»: %s"), tr(commands[cmd].name),
                   keys[0] ? keys : tr("no key"));
}

/* The key waiting is given to the command (in place of its keys, or with them). */
static void apply(Editor *e)
{
    int cmd = e->kcmd, r;

    e->kmode = KM_OFF;
    e->asking = NULL;
    if (!e->kadd)
        unbind_all(e, cmd);
    keymap_bind(&e->km, e->knew, cmd);
    e->msg[0] = '\0';
    r = keys_save(e);
    keys_reopen(e, (size_t)cmd);
    if (r == 0)
        say_keys(e, cmd);
}

/* Keys that do something of their own in the text (moving, deleting, new line). */
static int wired(Key k)
{
    switch (k.code) {
    case KEY_UP: case KEY_DOWN: case KEY_LEFT: case KEY_RIGHT: case KEY_HOME: case KEY_END:
    case KEY_PGUP: case KEY_PGDN: case KEY_DEL: case KEY_BACKSPACE: case KEY_ENTER:
    case KEY_TAB:
        return 1;
    default:
        return 0;
    }
}

/* The key pressed for the command: refused, asked about, or given. */
static void captured(Editor *e, Key k)
{
    char spec[48], name[48];
    int other;

    k = key_norm(k);
    key_format(k, 0, spec, sizeof spec);
    label(k, name, sizeof name);
    if (!(k.mods & (MOD_CTRL | MOD_ALT)) && k.code >= 0x20 && k.code < KEY_SPECIAL &&
        k.code != KEY_BACKSPACE) {
        editor_set_err(e, 0, tr("«%s» writes itself: use it with Ctrl or Alt (Esc to cancel)"),
                       name);
        return;
    }
    if (strchr(spec, '?') || strchr(spec, '#') || strchr(spec, '=')) {
        editor_set_err(e, 0, tr("«%s» cannot be written in the configuration (Esc to cancel)"),
                       name);
        return;
    }
    e->knew = k;
    other = keymap_find(&e->km, k);
    if (other >= 0 && other != e->kcmd) {
        e->kmode = KM_CONFIRM;
        e->asking = "sn";
        editor_set_msg(e, 0, tr("%s is the key of «%s»: give it to «%s»? (y/n)"), name,
                       tr(commands[other].name), tr(commands[e->kcmd].name));
        return;
    }
    if (other < 0 && wired(k)) {
        e->kmode = KM_CONFIRM;
        e->asking = "sn";
        editor_set_msg(e, 0, tr("%s moves or edits in the text: use it for «%s»? (y/n)"), name,
                       tr(commands[e->kcmd].name));
        return;
    }
    apply(e);
}

/* Keys that are no answer: they come by themselves (focus, a paste, a click). */
static int not_a_key(Key k)
{
    return k.code == KEY_NONE || k.code == KEY_PASTE || k.code == KEY_MOUSE ||
           k.code == KEY_EOF || k.code == KEY_CMD;
}

int editor_keys_mode(Editor *e, Key k)
{
    char name[48];
    int cmd;

    if (e->kmode == KM_OFF || k.code == KEY_FOCUS_IN || k.code == KEY_FOCUS_OUT)
        return 0;
    if (not_a_key(k))
        return 1;
    if (k.code == KEY_ESC && !k.mods) {
        e->kmode = KM_OFF;
        e->asking = NULL;
        e->msg[0] = '\0';
        return 1;
    }
    switch (e->kmode) {
    case KM_SET:
    case KM_ADD:
        captured(e, k);
        break;
    case KM_CONFIRM:
        if (k.code == 's' || k.code == 'S' || k.code == 'y' || k.code == 'Y') {
            apply(e);
        } else if (k.code == 'n' || k.code == 'N') {
            e->kmode = KM_OFF;
            e->asking = NULL;
            e->msg[0] = '\0';
        }
        break;
    case KM_TEST:
        k = key_norm(k);
        label(k, name, sizeof name);
        cmd = keymap_find(&e->km, k);
        editor_set_msg(e, 0, tr("%s: %s (another key, or Esc to finish)"), name,
                       cmd >= 0 ? tr(commands[cmd].name) : tr("no command"));
        break;
    default:
        break;
    }
    return 1;
}

/* The command of the item highlighted, or -1 (the test, nothing). */
static int chosen_cmd(const Editor *e)
{
    long idx = picker_chosen(&e->picker);

    return idx < 0 || e->pal[idx] == TEST_ITEM ? -1 : (int)e->pal[idx];
}

static void start_capture(Editor *e, int cmd, int add)
{
    e->kmode = add ? KM_ADD : KM_SET;
    e->kcmd = cmd;
    e->kadd = add;
    editor_set_msg(e, 0, add ? tr("Press the key to add to «%s» (Esc to cancel)")
                             : tr("Press the new key for «%s» (Esc to cancel)"),
                   tr(commands[cmd].name));
}

/* Canc: the key goes (of several, the one chosen in a list of them). */
static void remove_key(Editor *e, int cmd)
{
    Key k;
    char name[48];
    size_t i;

    if (!keymap_nth(&e->km, cmd, 0, &k)) {
        editor_set_msg(e, MSG_TTL_MS, tr("«%s» has no key"), tr(commands[cmd].name));
        return;
    }
    if (!keymap_nth(&e->km, cmd, 1, &k)) {
        keymap_first(&e->km, cmd, &k);
        keymap_bind(&e->km, k, -1);
        keys_save(e);
        keys_reopen(e, (size_t)cmd);
        say_keys(e, cmd);
        return;
    }
    e->kcmd = cmd;
    picker_open(&e->picker, tr("Remove the key"));
    e->picker_kind = PK_KEYDEL;
    for (i = 0; keymap_nth(&e->km, cmd, i, &k); i++) {
        label(k, name, sizeof name);
        picker_add(&e->picker, name);
    }
    picker_filter(&e->picker);
}

/* Ctrl+R: the default keys of the command again (taken from another command if need be). */
static void reset_keys(Editor *e, int cmd)
{
    Keymap def;
    Key k;
    size_t i;

    keymap_init(&def);
    unbind_all(e, cmd);
    for (i = 0; keymap_nth(&def, cmd, i, &k); i++)
        keymap_bind(&e->km, k, cmd);
    keymap_free(&def);
    keys_save(e);
    keys_reopen(e, (size_t)cmd);
    say_keys(e, cmd);
}

/* A query that is a key ("alt+t", "f10"): the command it is bound to goes first. */
static void key_first(Editor *e)
{
    Picker *p = &e->picker;
    char err[160];
    Key k;
    int cmd;
    size_t i;

    if (!strchr(p->query, '+') && !(p->query[0] == 'f' || p->query[0] == 'F'))
        return;
    if (key_parse(p->query, &k, err, sizeof err) < 0 || (cmd = keymap_find(&e->km, k)) < 0)
        return;
    for (i = 0; i < p->nitems; i++)
        if (e->pal[i] == (size_t)cmd && p->items[i][0] != PICKER_HEAD)
            break;
    if (i == p->nitems)
        return;
    if (p->nshown == 0 || p->shown[0] != i) {
        size_t j = 0;

        while (j < p->nshown && p->shown[j] != i)
            j++;
        if (j == p->nshown)
            p->nshown++;            /* not matched at all: shown anyway (room is there) */
        memmove(p->shown + 1, p->shown, j * sizeof *p->shown);
        p->shown[0] = i;
    }
    p->sel = p->top = 0;
}

int editor_keys_list_key(Editor *e, Key k)
{
    int cmd;

    if (e->picker_kind == PK_KEYDEL) {
        Key old;

        if (k.code == KEY_ESC || k.code == KEY_ENTER) {
            long idx = picker_chosen(&e->picker);

            if (k.code == KEY_ENTER && idx >= 0 &&
                keymap_nth(&e->km, e->kcmd, (size_t)idx, &old)) {
                keymap_bind(&e->km, old, -1);
                keys_save(e);
            }
            picker_close(&e->picker);
            keys_open(e, "", (size_t)e->kcmd);
            say_keys(e, e->kcmd);
            return 1;
        }
        return 0;
    }
    if (k.mods & MOD_ALT)
        return 0;
    cmd = chosen_cmd(e);
    if (k.code == KEY_ENTER) {
        if (picker_chosen(&e->picker) < 0)
            return 1;
        if (cmd < 0) {
            e->kmode = KM_TEST;
            editor_set_msg(e, 0, "%s", tr("Press a key to see what it does (Esc to finish)"));
        } else {
            start_capture(e, cmd, 0);
        }
        return 1;
    }
    if (cmd < 0)
        return 0;
    if (k.code == KEY_INS) {
        start_capture(e, cmd, 1);
        return 1;
    }
    if (k.code == KEY_DEL) {
        remove_key(e, cmd);
        return 1;
    }
    if (k.code == CTRL('r')) {
        reset_keys(e, cmd);
        return 1;
    }
    return 0;
}

void editor_keys_typed(Editor *e)
{
    if (e->picker.on && e->picker_kind == PK_KEYS)
        key_first(e);
}
