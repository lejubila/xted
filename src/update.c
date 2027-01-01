#include "update.h"
#include "sys.h"
#include "util.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* A version at s ("0.22.0"): digits and dots, starting and ending with a digit. Its length. */
static size_t version_len(const char *s, size_t n)
{
    size_t i = 0;

    while (i < n && ((s[i] >= '0' && s[i] <= '9') || s[i] == '.'))
        i++;
    while (i > 0 && s[i - 1] == '.')
        i--;
    return i > 0 && s[0] != '.' ? i : 0;
}

int upd_parse(const char *s, size_t n, char *out, size_t cap)
{
    size_t i;
    int found = 0;

    if (cap == 0)
        return 0;
    out[0] = '\0';
    for (i = 0; i + 5 < n; i++) {
        size_t len;
        char v[32];

        if (memcmp(s + i, "xted-", 5) != 0 || (i > 0 && s[i - 1] != ' ' && s[i - 1] != '*'))
            continue;
        len = version_len(s + i + 5, n - i - 5);
        if (len == 0 || len >= sizeof v || len >= cap)
            continue;
        memcpy(v, s + i + 5, len);
        v[len] = '\0';
        if (!found || upd_cmp(v, out) > 0) {
            memcpy(out, v, len + 1);
            found = 1;
        }
    }
    return found;
}

int upd_cmp(const char *a, const char *b)
{
    while (*a || *b) {
        unsigned long x = strtoul(a, NULL, 10), y = strtoul(b, NULL, 10);

        if (x != y)
            return x < y ? -1 : 1;
        a += strspn(a, "0123456789");
        b += strspn(b, "0123456789");
        if (*a == '.')
            a++;
        if (*b == '.')
            b++;
    }
    return 0;
}

void upd_load(const char *file, UpdState *st)
{
    FILE *f = file ? fopen(file, "r") : NULL;
    char line[128];

    memset(st, 0, sizeof *st);
    if (!f)
        return;
    while (fgets(line, sizeof line, f)) {
        size_t len;

        line[strcspn(line, "\r\n")] = '\0';
        if (strncmp(line, "checked ", 8) == 0) {
            st->checked = strtoll(line + 8, NULL, 10);
        } else if (strncmp(line, "latest ", 7) == 0) {
            len = version_len(line + 7, strlen(line + 7));
            if (len > 0 && len < sizeof st->latest && line[7 + len] == '\0')
                memcpy(st->latest, line + 7, len + 1);
        }
    }
    fclose(f);
    if (st->checked < 0)
        st->checked = 0;
}

int upd_save(const char *file, const UpdState *st)
{
    SBuf tmp = SBUF_INIT;
    FILE *f;
    int ok;

    if (!file)
        return -1;
    sbuf_addf(&tmp, "%s.tmp", file);
    f = fopen(tmp.p, "w");
    if (!f) {
        sbuf_free(&tmp);
        return -1;
    }
    fprintf(f, "checked %lld\n", st->checked);
    if (st->latest[0])
        fprintf(f, "latest %s\n", st->latest);
    ok = fclose(f) == 0 && sys_rename(tmp.p, file) == 0;
    if (!ok)
        remove(tmp.p);
    sbuf_free(&tmp);
    return ok ? 0 : -1;
}

char *upd_command(const char *repo)
{
    SBuf c = SBUF_INIT;

    /* curl is also in Windows 10 and 11; wget for the systems without it */
    sbuf_addf(&c, "curl -fsSL --max-time 10 %s/releases/latest/download/SHA256SUMS || "
                  "wget -qO- -T 10 %s/releases/latest/download/SHA256SUMS", repo, repo);
    sbuf_add(&c, "", 1);
    return sbuf_steal(&c);
}

char *upd_package_cmd(const char *mark, const char *repo, const char *ver)
{
    /* %U is the address of the file, %F its name */
    static const struct {
        const char *fmt, *cmd;
    } how[] = {
        { "deb", "    wget %U\n    sudo apt install ./%F\n" },
        { "rpm", "    sudo dnf install %U\n\n"
                 "    sudo zypper install --allow-unsigned-rpm %U    # openSUSE\n" },
        { "apk", "    wget %U\n    su -c 'apk add --allow-untrusted ./%F'\n" },
        { "archlinux", "    curl -fLO %U\n    sudo pacman -U ./%F\n" },
    };
    size_t i, l = strcspn(mark, " ");
    const char *name = mark + l, *at, *p;
    SBuf f = SBUF_INIT, c = SBUF_INIT;

    if (*name)
        name++;
    at = strchr(name, '@');
    /* the line becomes a command to copy: nothing but a plain file name */
    if (!at || name[strspn(name, "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz"
                                 "0123456789._-@")])
        return NULL;
    for (i = 0; i < sizeof how / sizeof *how; i++)
        if (strlen(how[i].fmt) == l && memcmp(how[i].fmt, mark, l) == 0)
            break;
    if (i == sizeof how / sizeof *how)
        return NULL;
    sbuf_addf(&f, "%.*s%s%s", (int)(at - name), name, ver, at + 1);
    for (p = how[i].cmd; *p; p++) {
        if (p[0] == '%' && p[1] == 'U')
            sbuf_addf(&c, "%s/releases/download/v%s/%s", repo, ver, f.p);
        else if (p[0] == '%' && p[1] == 'F')
            sbuf_adds(&c, f.p);
        else {
            sbuf_add(&c, p, 1);
            continue;
        }
        p++;
    }
    sbuf_add(&c, "", 1);
    sbuf_free(&f);
    return sbuf_steal(&c);
}
