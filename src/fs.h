#ifndef FORGE_FS_H
#define FORGE_FS_H

#include <stddef.h>

typedef enum { FS_NONE, FS_FILE, FS_DIR } FsKind;

typedef struct {
  char **items;
  size_t count;
  size_t cap;
} StrList;

FsKind fs_kind(const char *path);

/* Modification time in nanoseconds, or -1 if the file does not exist. */
long long fs_mtime_ns(const char *path);

/* Create path and any missing parents. 0 on success, -1 on error. */
int fs_mkdir_p(const char *path);

/* Recursively collect files under dir whose name ends in one of the
 * NULL-terminated suffixes, sorted. Hidden entries and symlinks are skipped. */
int fs_find_files(const char *dir, const char *const *suffixes, StrList *out);
int fs_find_c_files(const char *dir, StrList *out);

/* Directory part of path ("." when there is none). dir must hold
 * FORGE_PATH_MAX bytes. */
void fs_dir_of(const char *path, char *dir);

/* Read a whole file into a malloc'd NUL-terminated string (NULL on error). */
char *fs_read_all(const char *path);
/* Write data to path atomically (temp file + rename). 0 on success. */
int fs_write_all(const char *path, const char *data);

/* Delete a file or directory tree without following symlinks. */
int fs_remove_tree(const char *path);

int strlist_push(StrList *list, const char *s);
int strlist_pushf(StrList *list, const char *fmt, ...);
int strlist_contains(const StrList *list, const char *s);
void strlist_free(StrList *list);

#endif
