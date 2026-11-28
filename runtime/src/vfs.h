/* Virtual file system: game files by archive name ("code/menu.lua", "../../libs/x.lua"). */
#ifndef VFS_H
#define VFS_H
#include <stddef.h>

int   vfs_init(const char *data_dir);           /* dir produced by tools/sgr_unpack.py */
void *vfs_read(const char *name, size_t *size); /* malloc'd, NUL-terminated; NULL if missing */
int   vfs_exists(const char *name);
/* map archive name to host path (handles "../" -> "_up/"); returns static buffer */
const char *vfs_host_path(const char *name);
/* writable game root (install dir equivalent: lang/, save/, settings.txt) */
void vfs_set_root(const char *dir);
const char *vfs_root_path(const char *rel); /* "<root>/<rel>", static buffer */
#endif
