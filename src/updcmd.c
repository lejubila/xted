/* The check for a new version of xted: the command of update.c runs in the background at start
 * (once a day, unless update_check = off) or when asked, and the loop of next_key reads it. */
#include "editor.h"
#include "i18n.h"
#include "sys.h"
#include "update.h"
#include "util.h"
#include "version.h"

#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define UPD_POLL_MS 100
#define UPD_LIMIT_MS 20000      /* curl and wget give up after 10 s: this is in case they hang */
#define UPD_OUT_MAX 65536

static void set_latest(Editor *e, const char *v)
{
    if (v[0] && upd_cmp(v, XTED_VERSION) > 0)
        snprintf(e->upd.latest, sizeof e->upd.latest, "%s", v);
    else
        e->upd.latest[0] = '\0';
}

static void start(Editor *e, int manual)
{
    const char *over = getenv("XTED_UPDATE_CMD");
    char *cmd, err[200];

    if (e->upd.on) {
        e->upd.manual |= manual;
        return;
    }
    /* the tests and the smoke give their own command; an empty one checks nothing */
    if (over && !over[0]) {
        if (manual)
            editor_set_err(e, MSG_TTL_MS, "%s", tr("Cannot check for updates"));
        return;
    }
    cmd = over ? xstrdup(over) : upd_command(XTED_REPO);
    if (shell_start(&e->upd.job, cmd, NULL, err, sizeof err) < 0) {
        if (manual)
            editor_set_err(e, MSG_TTL_MS, "%s", tr("Cannot check for updates"));
        free(cmd);
        return;
    }
    free(cmd);
    e->upd.on = 1;
    e->upd.manual = manual;
    e->upd.out.len = 0;
    e->upd.t0 = mono_ms();
    if (manual)
        editor_set_msg(e, MSG_TTL_MS, "%s", tr("Checking for updates…"));
}

void editor_update_start(Editor *e)
{
    char *file;
    UpdState st;
    long long now = (long long)time(NULL);

    if (e->cfg.update_check == 0)
        return;
    file = recent_state_file("update");
    upd_load(file, &st);
    free(file);
    set_latest(e, st.latest);
    if (e->upd.latest[0])
        editor_set_msg(e, MSG_TTL_MS, tr("xted %s is available (Help › Check for updates)"),
                       e->upd.latest);
    /* a clock set back counts as a day gone */
    if (st.checked == 0 || now - st.checked >= UPD_EVERY_S || st.checked > now)
        start(e, 0);
}

int editor_update_timeout(const Editor *e)
{
    return e->upd.on ? UPD_POLL_MS : -1;
}

/* The commands of the package this xted was installed from (share/xted/package next to the
 * folder of the binary), or NULL. */
static char *package_cmd(const char *ver)
{
    char exe[4096], line[160] = "", *slash;
    long n = (long)sys_exe_path(exe, sizeof exe - 1);
    SBuf p = SBUF_INIT;
    FILE *f;

    if (n <= 0)
        return NULL;
    exe[n] = '\0';
    slash = strrchr(exe, '/');
    if (!slash)
        return NULL;
    *slash = '\0';
    sbuf_addf(&p, "%s/../share/xted/package", exe);
    f = fopen(p.p, "r");
    sbuf_free(&p);
    if (!f)
        return NULL;
    if (!fgets(line, sizeof line, f))
        line[0] = '\0';
    fclose(f);
    line[strcspn(line, "\r\n")] = '\0';
    return upd_package_cmd(line, XTED_REPO, ver);
}

/* The page of a new version: what it is and how to install it. */
static void show_page(Editor *e)
{
    SBuf t = SBUF_INIT;
    char *pkg = package_cmd(e->upd.latest);

    sbuf_addf(&t, tr("xted %s is available: this is %s.\n\n"), e->upd.latest, XTED_VERSION);
    sbuf_addf(&t, tr("What is new: %s/releases/tag/v%s\n\n"), XTED_REPO, e->upd.latest);
    if (pkg) {
        /* install.sh would put a second xted next to the one of the package */
        sbuf_adds(&t, tr("This xted comes from a package. To update it, in a terminal:\n\n"));
        sbuf_addf(&t, "%s\n", pkg);
        free(pkg);
    } else {
        sbuf_adds(&t, tr("To update on Linux and macOS, in a terminal:\n\n"));
        sbuf_addf(&t, "    curl -fsSL %s/releases/latest/download/install.sh | sh\n\n",
                  XTED_REPO);
        sbuf_adds(&t, tr("On Windows, in PowerShell:\n\n"));
        sbuf_addf(&t, "    irm %s/releases/latest/download/install.ps1 | iex\n\n", XTED_REPO);
    }
    sbuf_adds(&t, tr("The check at start can be turned off in Options (update_check = off).\n"));
    sbuf_add(&t, "", 1);
    editor_info_page(e, tr("[Update]"), t.p);
    sbuf_free(&t);
}

static void finish(Editor *e, int ok)
{
    char v[32] = "";
    int manual = e->upd.manual;

    e->upd.on = 0;
    e->upd.manual = 0;
    if (ok && upd_parse(e->upd.out.p ? e->upd.out.p : "", e->upd.out.len, v, sizeof v)) {
        UpdState st;
        char *file = recent_state_file("update");
        int had = e->upd.latest[0] != 0;

        st.checked = (long long)time(NULL);
        snprintf(st.latest, sizeof st.latest, "%s", v);
        upd_save(file, &st);
        free(file);
        set_latest(e, v);
        if (manual && e->upd.latest[0])
            show_page(e);
        else if (manual)
            editor_set_msg(e, MSG_TTL_MS, tr("xted %s is the latest version"), XTED_VERSION);
        else if (e->upd.latest[0] && !had)
            editor_set_msg(e, MSG_TTL_MS, tr("xted %s is available (Help › Check for updates)"),
                           e->upd.latest);
    } else if (manual) {
        editor_set_err(e, MSG_TTL_MS, "%s", tr("Cannot check for updates"));
    }
    e->upd.out.len = 0;
}

void editor_update_pump(Editor *e)
{
    char buf[4096];
    int guard = 0;

    if (!e->upd.on)
        return;
    while (e->upd.job.fd >= 0 && guard++ < 64) {
        long n = shell_read(&e->upd.job, buf, sizeof buf);

        if (n < 0)
            break;
        if (n == 0) {
            close(e->upd.job.fd);
            e->upd.job.fd = -1;
            break;
        }
        if (e->upd.out.len + (size_t)n <= UPD_OUT_MAX)
            sbuf_add(&e->upd.out, buf, (size_t)n);
    }
    if (e->upd.job.fd < 0 && shell_reap(&e->upd.job)) {
        int code = shell_exit_code(&e->upd.job);

        shell_close(&e->upd.job);
        finish(e, code == 0);
    } else if (mono_ms() - e->upd.t0 > UPD_LIMIT_MS) {
        shell_close(&e->upd.job);
        finish(e, 0);
    }
}

/* Help › Check for updates: asks now; with a new version the page of how to install it. */
void editor_cmd_check_updates(Editor *e)
{
    if (e->upd.latest[0] && !e->upd.on) {
        show_page(e);
        return;
    }
    start(e, 1);
}

void editor_cmd_toggle_update_check(Editor *e)
{
    e->cfg.update_check = e->cfg.update_check == 0 ? 1 : 0;
    e->pend |= PEND_UPDATE;
    if (!e->cfg.update_check)
        e->upd.latest[0] = '\0';
    editor_set_msg(e, MSG_TTL_MS, "%s", e->cfg.update_check ? tr("Update check at start on")
                                                          : tr("Update check at start off"));
}
