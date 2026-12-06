#include "sys.h"
#include "format.h"
#include "shell.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#define FMT_MAX_OUTPUT (64u << 20)

static int is_file(const char *dir, const char *name)
{
    char p[PATH_MAX + 64];
    struct stat st;

    snprintf(p, sizeof p, "%s/%s", dir, name);
    return stat(p, &st) == 0 && S_ISREG(st.st_mode);
}

/* 1 if the file dir/name has the text want (the first 256 KB of it). */
static int file_has(const char *dir, const char *name, const char *want)
{
    char p[PATH_MAX + 64], *t;
    FILE *f;
    size_t n;
    int r;

    snprintf(p, sizeof p, "%s/%s", dir, name);
    if (!(f = fopen(p, "rb")))
        return 0;
    t = xmalloc(256 * 1024 + 1);
    n = fread(t, 1, 256 * 1024, f);
    fclose(f);
    t[n] = '\0';
    r = strstr(t, want) != NULL;
    free(t);
    return r;
}

/* The edition of a Cargo.toml ("2021"), "" if it has none. */
static void cargo_edition(const char *dir, char *out, size_t cap)
{
    char p[PATH_MAX + 64], line[256];
    FILE *f;

    out[0] = '\0';
    snprintf(p, sizeof p, "%s/Cargo.toml", dir);
    if (!(f = fopen(p, "rb")))
        return;
    while (fgets(line, sizeof line, f)) {
        char *s = line, *q;

        while (*s == ' ' || *s == '\t')
            s++;
        if (strncmp(s, "edition", 7) != 0 || !(q = strchr(s, '"')))
            continue;
        q++;
        snprintf(out, cap, "%.*s", (int)strcspn(q, "\""), q);
        break;
    }
    fclose(f);
}

/* The program of the project (vendor/bin/pint, node_modules/.bin/prettier) or the one of PATH. */
static void prog(const char *dir, const char *local, const char *plain, char *out, size_t cap)
{
    if (is_file(dir, local))
        snprintf(out, cap, "\"%s/%s\"", dir, local);
    else
        snprintf(out, cap, "%s", plain);
}

static int lang_in(const char *lang, const char *list)
{
    size_t n = strlen(lang);
    const char *p = list;

    if (n == 0)
        return 0;                   /* plain text: strstr would find "" everywhere */
    while ((p = strstr(p, lang)) != NULL) {
        if ((p == list || p[-1] == '|') && (p[n] == '|' || p[n] == '\0'))
            return 1;
        p += n;
    }
    return 0;
}

/* What folder dir declares for lang; 1 with c->cmd and c->why if something. */
static int declared(const char *dir, const char *lang, FmtCmd *c)
{
    static const char *const prettier[] = {
        ".prettierrc", ".prettierrc.json", ".prettierrc.yaml", ".prettierrc.yml",
        ".prettierrc.json5", ".prettierrc.js", ".prettierrc.cjs", ".prettierrc.mjs",
        ".prettierrc.toml", "prettier.config.js", "prettier.config.cjs", "prettier.config.mjs",
        NULL
    };
    char p[PATH_MAX + 64];
    size_t i;

    if (strncmp(lang, "PHP", 3) == 0) {
        if (is_file(dir, "pint.json") || is_file(dir, "vendor/bin/pint")) {
            prog(dir, "vendor/bin/pint", "pint", p, sizeof p);
            snprintf(c->cmd, sizeof c->cmd, "%s -q %%t", p);
            snprintf(c->why, sizeof c->why, "%s",
                     is_file(dir, "pint.json") ? "pint.json" : "vendor/bin/pint");
            return 1;
        }
        for (i = 0; i < 2; i++) {
            const char *n = i ? ".php-cs-fixer.dist.php" : ".php-cs-fixer.php";

            if (is_file(dir, n)) {
                prog(dir, "vendor/bin/php-cs-fixer", "php-cs-fixer", p, sizeof p);
                snprintf(c->cmd, sizeof c->cmd, "%s fix --quiet %%t", p);
                snprintf(c->why, sizeof c->why, "%s", n);
                return 1;
            }
        }
        return 0;
    }
    if (strcmp(lang, "Python") == 0) {
        if (file_has(dir, "pyproject.toml", "[tool.black]")) {
            snprintf(c->cmd, sizeof c->cmd, "black -q -");
            snprintf(c->why, sizeof c->why, "pyproject.toml [tool.black]");
            return 1;
        }
        if (file_has(dir, "pyproject.toml", "[tool.ruff") || is_file(dir, "ruff.toml") ||
            is_file(dir, ".ruff.toml")) {
            snprintf(c->cmd, sizeof c->cmd, "ruff format --stdin-filename %%f -");
            snprintf(c->why, sizeof c->why, "%s", is_file(dir, "ruff.toml") ? "ruff.toml"
                     : is_file(dir, ".ruff.toml") ? ".ruff.toml" : "pyproject.toml [tool.ruff]");
            return 1;
        }
        return 0;
    }
    if (lang_in(lang, "JavaScript|TypeScript|CSS|JSON|Markdown|YAML|HTML")) {
        const char *why = NULL;

        for (i = 0; prettier[i] && !why; i++)
            if (is_file(dir, prettier[i]))
                why = prettier[i];
        if (!why && file_has(dir, "package.json", "\"prettier\":"))
            why = "package.json";
        if (!why)
            return 0;
        prog(dir, "node_modules/.bin/prettier", "prettier", p, sizeof p);
        snprintf(c->cmd, sizeof c->cmd, "%s --stdin-filepath %%f", p);
        snprintf(c->why, sizeof c->why, "%s", why);
        return 1;
    }
    if (strcmp(lang, "C") == 0) {
        if (!is_file(dir, ".clang-format") && !is_file(dir, "_clang-format"))
            return 0;
        snprintf(c->cmd, sizeof c->cmd, "clang-format --assume-filename=%%f");
        snprintf(c->why, sizeof c->why, "%s",
                 is_file(dir, ".clang-format") ? ".clang-format" : "_clang-format");
        return 1;
    }
    if (strcmp(lang, "Rust") == 0) {
        char ed[16];

        if (!is_file(dir, "Cargo.toml"))
            return 0;
        cargo_edition(dir, ed, sizeof ed);
        if (ed[0])
            snprintf(c->cmd, sizeof c->cmd, "rustfmt --emit stdout --edition %s", ed);
        else
            snprintf(c->cmd, sizeof c->cmd, "rustfmt --emit stdout");
        snprintf(c->why, sizeof c->why, "Cargo.toml");
        return 1;
    }
    return 0;
}

size_t fmt_presets(const char *lang, const char **out, size_t max)
{
    static const struct {
        const char *langs, *cmd;
    } known[] = {
        { "PHP|PHP/HTML", "pint -q %t" },
        { "PHP|PHP/HTML", "php-cs-fixer fix --quiet %t" },
        { "Python", "black -q -" },
        { "Python", "ruff format --stdin-filename %f -" },
        { "JavaScript|TypeScript|CSS|JSON|Markdown|YAML|HTML", "prettier --stdin-filepath %f" },
        { "C|Java|C#", "clang-format --assume-filename=%f" },
        { "Rust", "rustfmt --emit stdout" },
        { "Go", "gofmt" },
        { "Shell", "shfmt" },
        { "Lua", "stylua -" },
    };
    size_t i, n = 0;

    for (i = 0; lang && i < sizeof known / sizeof *known && n < max; i++)
        if (lang_in(lang, known[i].langs))
            out[n++] = known[i].cmd;
    return n;
}

/* The program's name: the first word of the command, without its folder. */
static void prog_name(const char *cmd, char *out, size_t cap)
{
    const char *s = cmd, *e, *b;
    char q = 0;

    while (*s == ' ')
        s++;
    if (*s == '"' || *s == '\'')
        q = *s++;
    for (e = s; *e && (q ? *e != q : *e != ' '); e++)
        ;
    for (b = e; b > s && b[-1] != '/' && b[-1] != '\\'; b--)
        ;
    snprintf(out, cap, "%.*s", (int)(e - b), b);
}

int fmt_choose(const char *setting, const char *lang, const char *path, const char *root,
               FmtCmd *c)
{
    char dir[PATH_MAX], *sl;

    memset(c, 0, sizeof *c);
    if (!setting || !setting[0] || strcmp(setting, "off") == 0 || !path)
        return 0;
    if (!sys_realpath(path, dir)) {
        snprintf(dir, sizeof dir, "%s", path);      /* not written yet */
    }
    sl = strrchr(dir, '/');
    if (sl)
        *sl = '\0';
    else
        snprintf(dir, sizeof dir, ".");
    if (strcmp(setting, "auto") != 0) {
        snprintf(c->cmd, sizeof c->cmd, "%s", setting);
        snprintf(c->cwd, sizeof c->cwd, "%s", root ? root : dir);
        prog_name(c->cmd, c->name, sizeof c->name);
        return 1;
    }
    /* auto: from the file's folder up to the project's root (the one with .git) or the top */
    if (strcmp(lang, "Go") == 0) {
        snprintf(c->cmd, sizeof c->cmd, "gofmt");
        snprintf(c->cwd, sizeof c->cwd, "%s", dir);
        snprintf(c->why, sizeof c->why, "Go");
        snprintf(c->name, sizeof c->name, "gofmt");
        return 1;
    }
    for (;;) {
        struct stat st;
        char git[PATH_MAX + 8];

        if (declared(dir, lang, c)) {
            snprintf(c->cwd, sizeof c->cwd, "%s", dir);
            prog_name(c->cmd, c->name, sizeof c->name);
            return 1;
        }
        snprintf(git, sizeof git, "%s/.git", dir);
        if (stat(git, &st) == 0 || !(sl = strrchr(dir, '/')) || sl == dir)
            return 0;
        *sl = '\0';
    }
}

/* s quoted for the shell that runs the commands. */
static void quote(SBuf *b, const char *s)
{
#ifdef _WIN32
    sbuf_adds(b, "\"");
    sbuf_adds(b, s);
    sbuf_adds(b, "\"");
#else
    sbuf_adds(b, "'");
    for (; *s; s++) {
        if (*s == '\'')
            sbuf_adds(b, "'\\''");
        else
            sbuf_add(b, s, 1);
    }
    sbuf_adds(b, "'");
#endif
}

/* The temporary file next to path: .name.xted-fmt.ext, so that the program finds the project's
 * rules and knows the language by the extension. */
static char *tmp_name(const char *path)
{
    const char *base = strrchr(path, '/'), *dot;
    SBuf b = SBUF_INIT;

    base = base ? base + 1 : path;
    dot = strrchr(base, '.');
    sbuf_add(&b, path, (size_t)(base - path));
    sbuf_adds(&b, ".");
    sbuf_add(&b, base, dot && dot != base ? (size_t)(dot - base) : strlen(base));
    sbuf_adds(&b, ".xted-fmt");
    if (dot && dot != base)
        sbuf_adds(&b, dot);
    sbuf_add(&b, "", 1);
    return sbuf_steal(&b);
}

/* The absolute form of path, also of a file not written yet (its folder exists). */
static char *abs_path(const char *path)
{
    char *r = sys_realpath(path, NULL), *dir, *sl;
    SBuf b = SBUF_INIT;

    if (r)
        return r;
    dir = xstrdup(path);
    sl = strrchr(dir, '/');
    if (sl)
        *sl = '\0';
    r = sys_realpath(sl ? (dir[0] ? dir : "/") : ".", NULL);
    free(dir);
    if (!r)
        return xstrdup(path);
    sbuf_adds(&b, r);
    sbuf_adds(&b, "/");
    sbuf_adds(&b, sl ? strrchr(path, '/') + 1 : path);
    sbuf_add(&b, "", 1);
    free(r);
    return sbuf_steal(&b);
}

static void first_line(const SBuf *e, char *out, size_t cap)
{
    size_t k = 0, s = 0;

    while (s < e->len && (e->p[s] == '\n' || e->p[s] == '\r' || e->p[s] == ' '))
        s++;
    while (s + k < e->len && e->p[s + k] != '\n' && e->p[s + k] != '\r')
        k++;
    snprintf(out, cap, "%.*s", (int)(k > 160 ? 160 : k), e->p + s);
}

int fmt_run(const FmtCmd *c, const char *path, const char *text, size_t n, SBuf *out, char *err,
            size_t ecap)
{
    SBuf cmd = SBUF_INIT, eb = SBUF_INIT, ob = SBUF_INIT;
    const char *argv[4], *p;
    char *tmp = NULL, *full = abs_path(path);
    int st = 0, r, ret = FMT_OK;

    err[0] = '\0';
    out->len = 0;
    path = full;                    /* the program runs in the project's folder */
    for (p = c->cmd; *p; p++) {
        if (*p != '%' || !p[1]) {
            sbuf_add(&cmd, p, 1);
            continue;
        }
        p++;
        if (*p == 'f') {
            quote(&cmd, path);
        } else if (*p == 't') {
            if (!tmp)
                tmp = tmp_name(path);
            quote(&cmd, tmp);
        } else {
            sbuf_add(&cmd, p, 1);
        }
    }
    sbuf_add(&cmd, "", 1);
    if (tmp) {
        FILE *f = fopen(tmp, "wb");

        if (!f || fwrite(text, 1, n, f) != n) {
            if (f)
                fclose(f);
            remove(tmp);
            snprintf(err, ecap, "%s", tmp);
            free(tmp);
            free(full);
            sbuf_free(&cmd);
            return FMT_ERROR;
        }
        fclose(f);
    }
    argv[0] = "/bin/sh";
    argv[1] = "-c";
    argv[2] = cmd.p;
    argv[3] = NULL;
    r = shell_capture(argv, c->cwd[0] ? c->cwd : NULL, tmp ? "" : text, tmp ? 0 : n,
                      tmp ? &ob : out, &eb, FMT_TIMEOUT_MS, FMT_MAX_OUTPUT, &st);
    if (r == -1) {
        ret = FMT_ERROR;
    } else if (r == -2) {
        ret = FMT_TIMEOUT;
    } else if (!WIFEXITED(st) || WEXITSTATUS(st) != 0) {
        /* 127: no such command for sh; 9009 for cmd.exe */
        ret = WIFEXITED(st) && (WEXITSTATUS(st) == 127 || WEXITSTATUS(st) == 9009) ? FMT_MISSING
                                                                                : FMT_FAILED;
        first_line(&eb, err, ecap);
        if (!err[0])
            first_line(tmp ? &ob : out, err, ecap);     /* some say it on stdout */
    } else if (tmp) {
        FILE *f = fopen(tmp, "rb");
        char chunk[8192];
        size_t k;

        if (!f) {
            ret = FMT_ERROR;
        } else {
            while ((k = fread(chunk, 1, sizeof chunk, f)) > 0)
                sbuf_add(out, chunk, k);
            fclose(f);
        }
    }
    if (tmp) {
        remove(tmp);
        free(tmp);
    }
    free(full);
    sbuf_free(&cmd);
    sbuf_free(&eb);
    sbuf_free(&ob);
    return ret;
}
