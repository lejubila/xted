#include "sys.h"
#include "doc.h"
#include "hex.h"
#include "image.h"
#include "md.h"
#include "editorconfig.h"
#include "i18n.h"
#include "util.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

Doc *doc_new(void)
{
    Doc *d = xmalloc(sizeof *d);

    memset(d, 0, sizeof *d);
    buf_init(&d->buf);
    d->tabw = 8;
    d->indent_w = 8;
    d->autosuggest = 1;
    d->autopair = 1;
    d->suggest_min = 2;
    d->enc_force = ENC_AUTO;
    return d;
}

void doc_free(Doc *d)
{
    if (!d)
        return;
    syn_free(d->syn);
    buf_free(&d->buf);
    free(d->title);
    free(d->rec_path);
    if (d->md) {
        md_free(d->md);
        free(d->md);
    }
    if (d->hex) {
        hex_free(d->hex);
        free(d->hex);
    }
    if (d->img) {
        imgdoc_free(d->img);
        free(d->img);
    }
    free(d);
}

void doc_set_syntax(Doc *d, Syntax *syn)
{
    syn_free(d->syn);
    d->syn = syn;
    d->buf.stable = 0;
}

static void record_disk(Doc *d)
{
    struct stat st;

    d->disk_known = 0;
    d->readonly = 0;
    if (!d->buf.path || stat(d->buf.path, &st) != 0)
        return;
    d->disk_known = 1;
    d->mtime = SYS_MTIME(st);
    d->size = st.st_size;
    d->ino = st.st_ino;
    d->readonly = access(d->buf.path, W_OK) != 0;
}

void doc_accept_disk(Doc *d)
{
    record_disk(d);
}

int doc_load(Doc *d, const char *path, char *err, size_t errlen)
{
    int enc = d->enc_force;

    if (enc == ENC_AUTO) {
        EcProps ec;

        if (editorconfig_lookup(path, &ec) > 0 && ec.charset[0])
            enc = buf_enc_parse(ec.charset);
    }
    if (buf_load_as(&d->buf, path, enc, d->enc_force != ENC_AUTO, err, errlen) < 0)
        return -1;
    record_disk(d);
    doc_set_syntax(d, syn_detect(&d->buf));
    return 0;
}

int doc_load_fd(Doc *d, int fd, char *err, size_t errlen)
{
    if (buf_load_fd(&d->buf, fd, err, errlen) < 0)
        return -1;
    d->disk_known = 0;
    doc_set_syntax(d, syn_detect(&d->buf));
    return 0;
}

long doc_save(Doc *d, const char *path, char *err, size_t errlen)
{
    int renamed = path && (!d->buf.path || strcmp(path, d->buf.path) != 0);
    long n = buf_save(&d->buf, path, err, errlen);

    if (n < 0)
        return -1;
    record_disk(d);
    if (renamed || !d->syn)
        doc_set_syntax(d, syn_detect(&d->buf));
    return n;
}

int doc_disk_changed(const Doc *d)
{
    struct stat st;

    if (!d->buf.path || !d->disk_known)
        return DISK_SAME;
    if (stat(d->buf.path, &st) != 0)
        return DISK_MISSING;
    if (SYS_MTIME(st).tv_sec != d->mtime.tv_sec || SYS_MTIME(st).tv_nsec != d->mtime.tv_nsec ||
        st.st_size != d->size || st.st_ino != d->ino)
        return DISK_CHANGED;
    return DISK_SAME;
}

int doc_reload(Doc *d, char *err, size_t errlen)
{
    char *path = d->buf.path ? xstrdup(d->buf.path) : NULL;
    int r;

    if (!path) {
        snprintf(err, errlen, tr("no file name"));
        return -1;
    }
    r = d->hex ? doc_load_hex(d, path, HEX_MEM_MAX, err, errlen)
        : d->img ? doc_load_image(d, path, err, errlen) : doc_load(d, path, err, errlen);
    free(path);
    return r;
}

int doc_load_hex(Doc *d, const char *path, size_t limit, char *err, size_t errlen)
{
    char *p = xstrdup(path);
    int ins;

    if (!d->hex) {
        d->hex = xmalloc(sizeof *d->hex);
        hex_init(d->hex);
    }
    ins = d->hex->ins;
    if (hex_load(d->hex, p, limit, err, errlen) < 0) {
        free(p);
        return -1;
    }
    d->hex->ins = ins;
    free(d->buf.path);
    d->buf.path = p;
    d->buf.modified = 0;
    d->buf.is_new = 0;
    record_disk(d);
    d->readonly |= d->hex->big;
    return 0;
}

int doc_load_image(Doc *d, const char *path, char *err, size_t errlen)
{
    ImgDoc *g = xmalloc(sizeof *g);
    struct stat st;

    memset(g, 0, sizeof *g);
    if (image_load(&g->im, path, err, errlen) < 0) {
        free(g);
        return -1;
    }
    g->checker = d->img ? d->img->checker : 1;
    g->fsize = stat(path, &st) == 0 ? (long long)st.st_size : 0;
    if (d->img) {
        imgdoc_free(d->img);
        free(d->img);
    }
    d->img = g;
    free(d->buf.path);
    d->buf.path = xstrdup(path);
    d->buf.modified = 0;
    d->buf.is_new = 0;
    record_disk(d);
    d->readonly = 1;
    return 0;
}

const char *doc_base_name(const Doc *d)
{
    const char *p = d->buf.path, *s;

    if (d->title)
        return d->title;
    if (!p)
        return tr("[Untitled]");
    s = strrchr(p, '/');
    return s && s[1] ? s + 1 : p;
}
