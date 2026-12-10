#include "vfs.h"
#include "plat.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <dirent.h>
#include <sys/stat.h>
#include <stdint.h>

static char g_data[512];
static char g_root[512] = ".";

static void pak_open(void);
int vfs_init(const char *data_dir)
{
    snprintf(g_data, sizeof g_data, "%s", data_dir);
    pak_open();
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

/* archive name -> path relative to the data dir: "../../libs/a.lua" -> "_up/_up/libs/a.lua"; collapses "./" and
   "a/../" pairs that stay inside; '*' -> '@' */
static const char *rel_path(const char *name)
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
    size_t o = 0;
    out[0] = 0;
    for (int i = 0; i < n && o < sizeof out; i++)
        o += (size_t)snprintf(out + o, sizeof out - o, i ? "/%s" : "%s", seg[i]);
    return out;
}

const char *vfs_host_path(const char *name)
{
    static char out[1100];
    snprintf(out, sizeof out, "%s/%s", g_data, rel_path(name));
    return out;
}

/* ---- pack (tools/package_psp.py): <data>.pak = "SKPK" u32 count, entries {u16 len, name, u32 off, u32 size,
   u32 x0, u32 x1}, then the files. x0/x1 = OGG sample count / rate | channels << 24 (0 otherwise). One open handle,
   sorted index: far fewer memory-stick directory lookups than loose files. */
typedef struct { const char *name; uint32_t off, size, x0, x1; } PakEnt;
static FILE *g_pak;
static PakEnt *g_ents;
static int g_nents;
static char g_pak_path[600];
static int ent_cmp(const void *a, const void *b) { return strcmp(((const PakEnt *)a)->name, ((const PakEnt *)b)->name); }
static uint32_t rd32(const uint8_t *p) { return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; }
static void pak_open(void)
{
    snprintf(g_pak_path, sizeof g_pak_path, "%s.pak", g_data);
    FILE *f = fopen(g_pak_path, "rb");
    if (!f) return;
    uint8_t h[8];
    if (fread(h, 1, 8, f) != 8 || memcmp(h, "SKPK", 4)) { fclose(f); return; }
    uint32_t n = rd32(h + 4), hdr = 0;
    /* index size: read entries one by one */
    g_ents = calloc(n, sizeof *g_ents);
    for (uint32_t i = 0; i < n; i++) {
        uint8_t l[2];
        if (fread(l, 1, 2, f) != 2) break;
        int nl = l[0] | l[1] << 8;
        char *nm = malloc((size_t)nl + 1);
        uint8_t v[16];
        if (fread(nm, 1, (size_t)nl, f) != (size_t)nl || fread(v, 1, 16, f) != 16) { free(nm); break; }
        nm[nl] = 0;
        g_ents[i] = (PakEnt){nm, rd32(v), rd32(v + 4), rd32(v + 8), rd32(v + 12)};
        g_nents++;
    }
    (void)hdr;
    qsort(g_ents, (size_t)g_nents, sizeof *g_ents, ent_cmp);
    setvbuf(f, NULL, _IOFBF, 16384);
    g_pak = f;
    fprintf(stderr, "[vfs] %s: %d files\n", g_pak_path, g_nents);
}
static const PakEnt *pak_find(const char *name)
{
    if (!g_pak) return NULL;
    PakEnt k = {rel_path(name), 0, 0, 0, 0};
    return bsearch(&k, g_ents, (size_t)g_nents, sizeof *g_ents, ent_cmp);
}
FILE *vfs_open_section(const char *name, uint32_t *len, uint32_t *x0, uint32_t *x1)
{
    const PakEnt *e = pak_find(name);
    if (!e) return NULL;
    FILE *f = fopen(g_pak_path, "rb");
    if (!f) return NULL;
    fseek(f, (long)e->off, SEEK_SET);
    *len = e->size;
    if (x0) *x0 = e->x0;
    if (x1) *x1 = e->x1;
    return f;
}

void *vfs_read(const char *name, size_t *size)
{
    plat_loading_tick();
    const PakEnt *e = pak_find(name);
    if (e) {
        char *buf = malloc((size_t)e->size + 1);
        fseek(g_pak, (long)e->off, SEEK_SET);
        if (!buf || fread(buf, 1, e->size, g_pak) != e->size) { free(buf); return NULL; }
        buf[e->size] = 0;
        if (size) *size = e->size;
        return buf;
    }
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
    if (pak_find(name)) return 1;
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
