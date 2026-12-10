#include "vfs.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <dirent.h>
#include <sys/stat.h>

static char g_data[512];
static char g_root[512] = ".";

int vfs_init(const char *data_dir)
{
    snprintf(g_data, sizeof g_data, "%s", data_dir);
    return 0;
}

void vfs_set_root(const char *dir) { snprintf(g_root, sizeof g_root, "%s", dir); }

/* read-only fallback root (PSP: install dir holds lang/, saves live in ms0:/PSP/SAVEDATA/...) */
static char g_root_ro[512];
void vfs_set_root_ro(const char *dir) { snprintf(g_root_ro, sizeof g_root_ro, "%s", dir); }

const char *vfs_root_path(const char *rel)
{
    static char out[1024];
    while (rel[0] == '.' && (rel[1] == '/' || rel[1] == '\\')) rel += 2;
    if (!strcmp(rel, ".")) rel = "";
    snprintf(out, sizeof out, "%s/%s", g_root, rel);
    for (char *c = out; *c; c++) if (*c == '\\') *c = '/';
    return out;
}

const char *vfs_root_rpath(const char *rel)
{
    const char *p = vfs_root_path(rel);
    if (!g_root_ro[0]) return p;
    struct stat st;
    if (stat(p, &st) == 0) return p;
    static char out[1024];
    while (rel[0] == '.' && (rel[1] == '/' || rel[1] == '\\')) rel += 2;
    if (!strcmp(rel, ".")) rel = "";
    snprintf(out, sizeof out, "%s/%s", g_root_ro, rel);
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
            memcpy(seg[n], s, len); seg[n][len] = 0;
            for (char *c = seg[n]; *c; c++) if (*c == '*') *c = '@';  /* glob listings: '*' is illegal on FAT */
            n++;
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

void *vfs_read_root(const char *rel, size_t *size)
{
    FILE *f = fopen(vfs_root_rpath(rel), "rb");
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

int vfs_glob(const char *pattern, vfs_glob_cb cb, void *ud)
{
    const char *star = strstr(pattern, "<*>");
    if (!star) {
        FILE *f = fopen(vfs_root_rpath(pattern), "rb");
        if (f) fclose(f);
        if (vfs_exists(pattern) || f) { cb(pattern, NULL, ud); return 1; }
        return 0;
    }
    char pre[512], suf[256], key[800];
    size_t pl = (size_t)(star - pattern);
    if (pl >= sizeof pre) return 0;
    memcpy(pre, pattern, pl); pre[pl] = 0;
    snprintf(suf, sizeof suf, "%s", star + 3);
    snprintf(key, sizeof key, "%s*%s", pre, suf);
    int n = 0;
    char seen[1024][96]; int nseen = 0;
    size_t len;
    char *list = vfs_read(key, &len);  /* archive listing: space-separated paths */
    if (list) {
        for (size_t i = 0; i < len; i++) if (!list[i]) list[i] = ' '; /* listing is NUL-separated */
        char *sv = NULL;
        for (char *tok = strtok_r(list, " \n\r\t", &sv); tok; tok = strtok_r(NULL, " \n\r\t", &sv)) {
            size_t tl = strlen(tok), sl = strlen(suf);
            if (tl < pl + sl || strncmp(tok, pre, pl) || strcmp(tok + tl - sl, suf)) continue;
            char cap[256];
            size_t cl = tl - pl - sl;
            if (cl >= sizeof cap) continue;
            memcpy(cap, tok + pl, cl); cap[cl] = 0;
            if (nseen < 1024) snprintf(seen[nseen++], 96, "%s", cap);
            cb(tok, cap, ud); n++;
        }
        free(list);
    }
    /* disk: directory part of prefix */
    char dir[512]; const char *slash = strrchr(pre, '/');
    size_t dl = slash ? (size_t)(slash - pre) : 0;
    memcpy(dir, pre, dl); dir[dl] = 0;
    const char *fpre = slash ? slash + 1 : pre;
    for (int pass = 0; pass < 2; pass++) {
    if (pass && !g_root_ro[0]) break;
    if (pass) snprintf(key, sizeof key, "%s/%s", g_root_ro, dl ? dir : ".");
    DIR *d = opendir(pass ? key : vfs_root_path(dl ? dir : "."));
    if (d) {
        struct dirent *e;
        while ((e = readdir(d))) {
            const char *nm = e->d_name;
            size_t nl = strlen(nm), fl = strlen(fpre), sl = strlen(suf);
            if (nl < fl + sl || strncmp(nm, fpre, fl) || strcmp(nm + nl - sl, suf)) continue;
            char cap[256], path[800];
            size_t cl = nl - fl - sl;
            if (cl >= sizeof cap) continue;
            memcpy(cap, nm + fl, cl); cap[cl] = 0;
            int dup = 0;
            for (int i = 0; i < nseen; i++) if (!strcmp(seen[i], cap)) { dup = 1; break; }
            if (dup) continue;
            if (nseen < 1024) snprintf(seen[nseen++], 96, "%s", cap);
            snprintf(path, sizeof path, "%s%s", pre, nm + fl);
            cb(path, cap, ud); n++;
        }
        closedir(d);
    }
    }
    return n;
}
