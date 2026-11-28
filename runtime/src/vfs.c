#include "vfs.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static char g_data[512];
static char g_root[512] = ".";

int vfs_init(const char *data_dir)
{
    snprintf(g_data, sizeof g_data, "%s", data_dir);
    return 0;
}

void vfs_set_root(const char *dir) { snprintf(g_root, sizeof g_root, "%s", dir); }

const char *vfs_root_path(const char *rel)
{
    static char out[1024];
    while (rel[0] == '.' && (rel[1] == '/' || rel[1] == '\\')) rel += 2;
    if (!strcmp(rel, ".")) rel = "";
    snprintf(out, sizeof out, "%s/%s", g_root, rel);
    for (char *c = out; *c; c++) if (*c == '\\') *c = '/';
    return out;
}

/* "../../libs/a.lua" -> "<data>/_up/_up/libs/a.lua"; collapses "./" and "a/../" pairs that stay inside. */
const char *vfs_host_path(const char *name)
{
    static char out[1024];
    char seg[64][128];
    int n = 0;
    const char *p = name;
    while (*p) {
        const char *s = p;
        while (*p && *p != '/' && *p != '\\') p++;
        size_t len = (size_t)(p - s);
        if (len == 0 || (len == 1 && s[0] == '.')) { /* skip */ }
        else if (len == 2 && s[0] == '.' && s[1] == '.') {
            if (n > 0 && strcmp(seg[n - 1], "_up") != 0) n--;
            else if (n < 64) strcpy(seg[n++], "_up");
        } else if (n < 64 && len < 128) {
            memcpy(seg[n], s, len); seg[n][len] = 0; n++;
        }
        if (*p) p++;
    }
    size_t o = (size_t)snprintf(out, sizeof out, "%s", g_data);
    for (int i = 0; i < n && o < sizeof out; i++)
        o += (size_t)snprintf(out + o, sizeof out - o, "/%s", seg[i]);
    return out;
}

void *vfs_read(const char *name, size_t *size)
{
    FILE *f = fopen(vfs_host_path(name), "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    char *buf = malloc((size_t)n + 1);
    if (buf && fread(buf, 1, (size_t)n, f) != (size_t)n) { free(buf); buf = NULL; }
    fclose(f);
    if (!buf) return NULL;
    buf[n] = 0;
    if (size) *size = (size_t)n;
    return buf;
}

int vfs_exists(const char *name)
{
    FILE *f = fopen(vfs_host_path(name), "rb");
    if (f) fclose(f);
    return f != NULL;
}
