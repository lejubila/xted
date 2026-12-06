/* Lists of commands to choose from: the ones of Alt+R and Alt+K (kept in [run] and [filters] of
 * the user's configuration and of the project's .xted, and the ones run last), and the
 * formatters of a language ("Formatter…"). */

#include "sys.h"
#include "cfgsave.h"
#include "cmdhist.h"
#include "config.h"
#include "edit.h"
#include "editor.h"
#include "format.h"
#include "i18n.h"
#include "picker.h"
#include "recent.h"
#include "run.h"
#include "syntax.h"
#include "utf8.h"
#include "util.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { FROM_QUERY, FROM_PROJECT, FROM_USER, FROM_RECENT, FROM_HEAD, FROM_OTHER };

typedef struct {
    char *cmd;              /* what the item runs (or the value of "format ="); NULL: none */
    char *name;             /* its name in [run] or [filters] */
    int from;               /* FROM_* */
} CmdItem;

struct CmdList {
    int kind;               /* CMDS_RUN, CMDS_FILTER; -1 for the formatters */
    CmdItem *it;            /* one for each item of the picker, in its order */
    size_t n;
    char *proj;             /* the project's .xted read for the list, NULL if none */
    int then_format;        /* the formatter was asked by Alt+Shift+F: format once chosen */
};

static void items_free(struct CmdList *c)
{
    size_t i;

    for (i = 0; i < c->n; i++) {
        free(c->it[i].cmd);
        free(c->it[i].name);
    }
    free(c->it);
    c->it = NULL;
    c->n = 0;
    free(c->proj);
    c->proj = NULL;
}

void editor_cmdlist_free(Editor *e)
{
    if (!e->cmdl)
        return;
    items_free(e->cmdl);
    free(e->cmdl);
    e->cmdl = NULL;
}

static struct CmdList *list_of(Editor *e)
{
    if (!e->cmdl) {
        e->cmdl = xmalloc(sizeof *e->cmdl);
        memset(e->cmdl, 0, sizeof *e->cmdl);
    }
    return e->cmdl;
}

/* An item of the picker: "name<US>command", with its own data. */
static void item(Editor *e, const char *name, const char *cmd, int from)
{
    struct CmdList *c = e->cmdl;
    SBuf b = SBUF_INIT;

    c->it = xrealloc(c->it, (c->n + 1) * sizeof *c->it);
    c->it[c->n].cmd = cmd && from != FROM_HEAD ? xstrdup(cmd) : NULL;
    c->it[c->n].name = name && from != FROM_HEAD ? xstrdup(name) : NULL;
    c->it[c->n].from = from;
    c->n++;
    if (from == FROM_HEAD || from == FROM_QUERY) {
        if (from == FROM_HEAD)
            sbuf_add(&b, "\x01", 1);
        sbuf_adds(&b, name);
    } else {
        int w;

        sbuf_adds(&b, name ? name : "");
        w = (int)utf8_cols(b.p, b.len, b.len, 0);
        e->pal_w1 = w > e->pal_w1 ? w : e->pal_w1;
        sbuf_adds(&b, "\x1f");
        sbuf_adds(&b, cmd ? cmd : "");
    }
    sbuf_add(&b, "", 1);
    picker_add(&e->picker, b.p);
    sbuf_free(&b);
}

/* Where the project's .xted is looked for: from the document's file, else the folder. */
static const char *project_base(const Editor *e)
{
    return e->doc->buf.path && !e->doc->scratch ? e->doc->buf.path : "./.";
}

static int listed(const struct CmdList *c, const char *cmd)
{
    size_t i;

    for (i = 0; i < c->n; i++)
        if (c->it[i].cmd && strcmp(c->it[i].cmd, cmd) == 0)
            return 1;
    return 0;
}

static void list_open(Editor *e, int kind, long sel)
{
    struct CmdList *c = list_of(e);
    Config pc;
    char *file, *rec[CMDHIST_MAX];
    size_t i, nrec = 0;
    int heads = 0;

    items_free(c);
    c->kind = kind;
    picker_open(&e->picker, kind == CMDS_RUN ? tr("Run") : tr("Filter"));
    e->picker_kind = PK_CMDLIST;
    e->picker.free_row = 1;
    e->pal_w1 = 0;
    item(e, kind == CMDS_RUN ? tr("Run:") : tr("Filter with:"), NULL, FROM_QUERY);
    config_init(&pc);
    c->proj = cfgsave_find_project(project_base(e));
    if (c->proj && config_load_file(&pc, c->proj) && pc.ncmds[kind] > 0) {
        item(e, tr("Project"), NULL, FROM_HEAD);
        heads++;
        for (i = 0; i < pc.ncmds[kind]; i++)
            item(e, pc.cmds[kind][i].name, pc.cmds[kind][i].cmd, FROM_PROJECT);
    }
    config_free(&pc);
    if (e->cfg.ncmds[kind] > 0) {
        item(e, tr("Saved"), NULL, FROM_HEAD);
        heads++;
        for (i = 0; i < e->cfg.ncmds[kind]; i++)
            item(e, e->cfg.cmds[kind][i].name, e->cfg.cmds[kind][i].cmd, FROM_USER);
    }
    if ((file = recent_state_file("commands")) != NULL) {
        nrec = cmdhist_load(file, kind, rec, CMDHIST_MAX);
        free(file);
    }
    for (i = 0; i < nrec; i++) {
        if (!listed(c, rec[i])) {
            if (heads >= 0) {
                item(e, tr("Recent"), NULL, FROM_HEAD);
                heads = -1;
            }
            item(e, "", rec[i], FROM_RECENT);
        }
        free(rec[i]);
    }
    picker_filter(&e->picker);
    if (sel > 0 && (size_t)sel < e->picker.nitems)
        picker_select_item(&e->picker, (size_t)sel);
    if (c->n == 1)
        editor_set_msg(e, MSG_TTL_MS, "%s",
                       tr("Type a command; Ins keeps it in the list"));
}

void editor_cmd_run_list(Editor *e)
{
    list_open(e, CMDS_RUN, -1);
}

void editor_cmd_filter_list(Editor *e)
{
    list_open(e, CMDS_FILTER, -1);
}

static void note(int kind, const char *cmd, int add)
{
    char *file = recent_state_file("commands");

    if (file)
        cmdhist_note(file, kind, cmd, add);
    free(file);
}

static void run_it(Editor *e, int kind, const char *cmd)
{
    if (kind == CMDS_RUN) {
        if (e->run.on &&
            editor_ask(e, tr("A command is running. Stop it? (y = yes, n = no)"), "sn") != 's')
            return;
        run_command(e, cmd);
    } else {
        snprintf(e->run.filter, sizeof e->run.filter, "%s", cmd);
        edit_filter_cmd(e, cmd);
    }
    note(kind, cmd, 1);
}

/* A name can be a key of the configuration: no "=", no "#", not a section. */
static int name_ok(const char *s)
{
    return *s && *s != '[' && !strchr(s, '=') && !strchr(s, '#');
}

static int drop_name(const char *key, void *ctx)
{
    return strcmp(key, ctx) == 0;
}

/* Keeps cmd with a name in the user's file or the project's .xted. */
static void keep(Editor *e, int kind, const char *cmd)
{
    struct CmdList *c = e->cmdl;
    char name[64], file[4096], err[300], q[300];
    const char *sec = config_cmd_section(kind);
    CfgPair p;
    int where;

    if (strchr(cmd, '#')) {
        editor_set_err(e, MSG_TTL_MS, "%s",
                       tr("A command cannot hold «#» (it starts a comment)"));
        return;
    }
    for (;;) {
        if (editor_prompt(e, tr("Name of the command: "), "", name, sizeof name) == 0)
            return;
        if (name_ok(name))
            break;
        editor_set_err(e, MSG_TTL_MS, "%s", tr("Invalid name: no «=», «#» or «[»"));
    }
    snprintf(q, sizeof q, "%s",
             tr("Keep it in: u = your configuration, p = the project (.xted), Esc = cancel"));
    where = editor_ask(e, q, "up");
    if (where == 0)
        return;
    if (where == 'p') {
        if (c->proj) {
            snprintf(file, sizeof file, "%s", c->proj);
        } else {
            char *root = cfgsave_project_root(project_base(e));

            snprintf(file, sizeof file, "%s/.xted", root);
            free(root);
        }
    } else if (e->cfgdir) {
        snprintf(file, sizeof file, "%s/config", e->cfgdir);
    } else {
        editor_set_err(e, MSG_TTL_MS, "%s", tr("No configuration folder (HOME is not set)"));
        return;
    }
    p.key = name;
    p.value = cmd;
    if (cfgsave_replace(file, sec, drop_name, name, &p, 1, err, sizeof err) < 0) {
        editor_set_err(e, MSG_TTL_MS, "%s", err);
        return;
    }
    if (where == 'u')
        config_cmd_set(&e->cfg, kind, name, cmd);
    editor_set_msg(e, MSG_TTL_MS, tr("«%s» kept in %s"), name, file);
}

/* Takes an item away: from its file, or from the commands run last. */
static void forget(Editor *e, const CmdItem *it, int kind)
{
    char file[4096], err[300], q[300];

    if (it->from == FROM_RECENT) {
        note(kind, it->cmd, 0);
        return;
    }
    snprintf(q, sizeof q, tr("Remove «%s»? (y/n)"), it->name);
    if (editor_ask(e, q, "sn") != 's')
        return;
    if (it->from == FROM_PROJECT)
        snprintf(file, sizeof file, "%s", e->cmdl->proj);
    else
        snprintf(file, sizeof file, "%s/config", e->cfgdir ? e->cfgdir : ".");
    if (cfgsave_replace(file, config_cmd_section(kind), drop_name, it->name, NULL, 0, err,
                        sizeof err) < 0) {
        editor_set_err(e, MSG_TTL_MS, "%s", err);
        return;
    }
    if (it->from == FROM_USER)
        config_cmd_set(&e->cfg, kind, it->name, NULL);
    editor_set_msg(e, MSG_TTL_MS, tr("«%s» removed"), it->name);
}

/* ---- formatters ------------------------------------------------------------ */

static int format_on(const Doc *d, const char *v)
{
    return strcmp(d->format[0] ? d->format : "off", v) == 0;
}

static void fmt_item(Editor *e, const char *name, const char *what, const char *value, int from)
{
    const char *on = e->glyphs == GLYPHS_ASCII ? "* " : "\xe2\x97\x8f ";
    SBuf b = SBUF_INIT;

    sbuf_adds(&b, value && format_on(e->doc, value) ? on : "  ");
    sbuf_adds(&b, name);
    sbuf_add(&b, "", 1);
    item(e, b.p, what, from);
    free(e->cmdl->it[e->cmdl->n - 1].cmd);
    e->cmdl->it[e->cmdl->n - 1].cmd = value ? xstrdup(value) : NULL;
    sbuf_free(&b);
}

static void formatter_open(Editor *e, int then_format)
{
    struct CmdList *c = list_of(e);
    const Doc *d = e->doc;
    const char *lang = d->syn ? syn_name(d->syn) : NULL, *pre[8];
    char what[PATH_MAX + 300];
    size_t i, n = fmt_presets(lang, pre, 8);
    FmtCmd f;
    int custom;

    items_free(c);
    c->kind = -1;
    c->then_format = then_format;
    snprintf(what, sizeof what, tr("Formatter (%s)"), lang ? lang : tr("plain text"));
    picker_open(&e->picker, what);
    e->picker_kind = PK_FORMATTER;
    e->pal_w1 = 0;
    if (!d->buf.path)
        snprintf(what, sizeof what, "%s", tr("what the project declares (the file needs a name)"));
    else if (fmt_choose("auto", lang ? lang : "", d->buf.path, e->root, &f))
        snprintf(what, sizeof what, tr("now %s (%s)"), f.name, f.why);
    else
        snprintf(what, sizeof what, "%s", tr("the project declares none"));
    fmt_item(e, "auto", what, "auto", FROM_USER);
    fmt_item(e, "off", tr("no formatting"), "off", FROM_USER);
    custom = d->format[0] && !format_on(d, "auto") && !format_on(d, "off");
    for (i = 0; i < n; i++) {
        char name[64];

        snprintf(name, sizeof name, "%.*s", (int)strcspn(pre[i], " "), pre[i]);
        fmt_item(e, name, pre[i], pre[i], FROM_USER);
        if (format_on(d, pre[i]))
            custom = 0;
    }
    if (custom)
        fmt_item(e, tr("custom"), d->format, d->format, FROM_USER);
    snprintf(what, sizeof what, tr("%s the file, %s a copy the program rewrites"), "%f", "%t");
    fmt_item(e, tr("Other command…"), what, NULL, FROM_OTHER);
    picker_filter(&e->picker);
    for (i = 0; i < c->n; i++)
        if (c->it[i].cmd && format_on(d, c->it[i].cmd))
            picker_select_item(&e->picker, i);
}

void editor_cmd_formatter(Editor *e)
{
    formatter_open(e, 0);
}

void editor_formatter_ask(Editor *e)
{
    formatter_open(e, 1);
    editor_set_msg(e, MSG_TTL_MS, tr("No formatter for %s: choose one"),
                   e->doc->syn ? syn_name(e->doc->syn) : tr("plain text"));
}

static void formatter_set(Editor *e, const char *value)
{
    Doc *d = e->doc;
    int then = e->cmdl->then_format;

    snprintf(d->man_format, sizeof d->man_format, "%s", value);
    editor_apply_cfg(e, d);
    editor_set_msg(e, MSG_TTL_MS, tr("Formatter: %s («Save settings…» keeps it)"), value);
    if (then && strcmp(value, "off") != 0)
        editor_cmd_format(e);
}

static int formatter_key(Editor *e, Key k)
{
    struct CmdList *c = e->cmdl;
    long idx;
    char cmd[256];

    if (k.code != KEY_ENTER && k.code != CTRL('e'))
        return 0;
    idx = picker_chosen(&e->picker);
    if (idx < 0 || (size_t)idx >= c->n)
        return 1;
    picker_close(&e->picker);
    if (k.code == KEY_ENTER && c->it[idx].cmd) {
        formatter_set(e, c->it[idx].cmd);
        return 1;
    }
    /* another command, or the one chosen changed first */
    if (editor_prompt(e, tr("Formatter command: "),
                      c->it[idx].cmd && c->it[idx].from != FROM_OTHER ? c->it[idx].cmd : "",
                      cmd, sizeof cmd) > 0)
        formatter_set(e, cmd);
    return 1;
}

/* ---- keys ------------------------------------------------------------------ */

int editor_cmdlist_key(Editor *e, Key k)
{
    struct CmdList *c = e->cmdl;
    const CmdItem *it;
    char cmd[sizeof e->run.cmd], edited[sizeof e->run.cmd];
    long idx;
    int kind;

    if (!c || !e->picker.on || k.mods & MOD_ALT)
        return 0;
    if (e->picker_kind == PK_FORMATTER)
        return formatter_key(e, k);
    if (e->picker_kind != PK_CMDLIST ||
        (k.code != KEY_ENTER && k.code != KEY_INS && k.code != KEY_DEL && k.code != CTRL('e')))
        return 0;
    kind = c->kind;
    idx = picker_chosen(&e->picker);
    it = idx >= 0 && (size_t)idx < c->n ? &c->it[idx] : NULL;
    if (it && it->from == FROM_QUERY)
        snprintf(cmd, sizeof cmd, "%.*s", (int)e->picker.qlen, e->picker.query);
    else
        snprintf(cmd, sizeof cmd, "%s", it && it->cmd ? it->cmd : "");
    if (k.code == KEY_DEL) {
        if (!it || !it->cmd)
            return 1;
        picker_close(&e->picker);
        forget(e, it, kind);
        list_open(e, kind, idx > 1 ? idx - 1 : -1);
        return 1;
    }
    if (!cmd[0] && k.code != CTRL('e'))
        return 1;                           /* nothing typed, nothing chosen */
    picker_close(&e->picker);
    if (k.code == KEY_INS) {
        keep(e, kind, cmd);
        list_open(e, kind, -1);
        return 1;
    }
    if (k.code == CTRL('e')) {
        if (editor_prompt(e, kind == CMDS_RUN ? tr("Run: ") : tr("Filter with: "), cmd, edited,
                          sizeof edited) == 0)
            return 1;
        snprintf(cmd, sizeof cmd, "%s", edited);
    }
    run_it(e, kind, cmd);
    return 1;
}
