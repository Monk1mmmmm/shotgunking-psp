/* Virtual file system: game files by archive name ("code/menu.lua", "../../libs/x.lua"). */
#ifndef VFS_H
#define VFS_H
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

int   vfs_init(const char *data_dir);           /* dir produced by tools/sgr_unpack.py */
void *vfs_read(const char *name, size_t *size); /* malloc'd, NUL-terminated; NULL if missing */
int   vfs_exists(const char *name);
/* archive file inside <data>.pak: new FILE* positioned at its start, *len bytes; x0/x1 = pack metadata (OGG:
   samples, rate | channels << 24). NULL if there is no pack or the file is not in it. */
FILE *vfs_open_section(const char *name, uint32_t *len, uint32_t *x0, uint32_t *x1);
/* map archive name to host path (handles "../" -> "_up/"); returns static buffer */
const char *vfs_host_path(const char *name);
/* writable game root (install dir equivalent: lang/, save/, settings.txt) */
void vfs_set_root(const char *dir);
void vfs_set_root_ro(const char *dir);     /* read-only fallback for root reads */
const char *vfs_root_rpath(const char *rel); /* root path if it exists there, else the fallback */
const char *vfs_root_path(const char *rel); /* "<root>/<rel>", static buffer */
void *vfs_read_root(const char *rel, size_t *size);  /* read from disk root */
/* expand "dir/pre<*>suf" against archive glob listings + disk root; cb(path, capture) per match.
   Returns match count. Without "<*>": single exact path if it exists (capture NULL). */
typedef void (*vfs_glob_cb)(const char *path, const char *capture, void *ud);
int vfs_glob(const char *pattern, vfs_glob_cb cb, void *ud);
#endif
