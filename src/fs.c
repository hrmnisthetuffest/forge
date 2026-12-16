#define _XOPEN_SOURCE 700
#include "fs.h"

#include "config.h"

#include <dirent.h>
#include <errno.h>
#include <ftw.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define MAX_DEPTH 64

FsKind fs_kind(const char *path) {
  struct stat st;
  if (stat(path, &st) != 0)
    return FS_NONE;
  return S_ISDIR(st.st_mode) ? FS_DIR : FS_FILE;
}

long long fs_mtime_ns(const char *path) {
  struct stat st;
  if (stat(path, &st) != 0)
    return -1;
#ifdef __APPLE__
  return (long long)st.st_mtimespec.tv_sec * 1000000000LL +
         st.st_mtimespec.tv_nsec;
#else
  return (long long)st.st_mtim.tv_sec * 1000000000LL + st.st_mtim.tv_nsec;
#endif
}

void fs_dir_of(const char *path, char *dir) {
  const char *slash = strrchr(path, '/');
  if (slash == NULL) {
    strcpy(dir, ".");
  } else if (slash == path) {
    strcpy(dir, "/");
  } else {
    size_t n = (size_t)(slash - path);
    if (n >= FORGE_PATH_MAX)
      n = FORGE_PATH_MAX - 1;
    memcpy(dir, path, n);
    dir[n] = '\0';
  }
}

int fs_mkdir_p(const char *path) {
  char buf[FORGE_PATH_MAX];
  size_t len = strlen(path);
  if (len == 0 || len >= sizeof(buf)) {
    fprintf(stderr, "forge: invalid directory path\n");
    return -1;
  }
  memcpy(buf, path, len + 1);

  for (size_t i = 1; i <= len; i++) {
    if (buf[i] != '/' && buf[i] != '\0')
      continue;
    char saved = buf[i];
    buf[i] = '\0';
    if (mkdir(buf, 0755) != 0 && errno != EEXIST) {
      fprintf(stderr, "forge: cannot create directory '%s': %s\n", buf,
              strerror(errno));
      return -1;
    }
    buf[i] = saved;
  }

  if (fs_kind(path) != FS_DIR) {
    fprintf(stderr, "forge: '%s' exists but is not a directory\n", path);
    return -1;
  }
  return 0;
}

int strlist_push(StrList *list, const char *s) {
  if (list->count == list->cap) {
    size_t cap = list->cap ? list->cap * 2 : 16;
    char **items = realloc(list->items, cap * sizeof(char *));
    if (items == NULL)
      return -1;
    list->items = items;
    list->cap = cap;
  }
  char *copy = strdup(s);
  if (copy == NULL)
    return -1;
  list->items[list->count++] = copy;
  return 0;
}

int strlist_pushf(StrList *list, const char *fmt, ...) {
  va_list ap, ap2;
  va_start(ap, fmt);
  va_copy(ap2, ap);
  int n = vsnprintf(NULL, 0, fmt, ap);
  va_end(ap);
  if (n < 0) {
    va_end(ap2);
    return -1;
  }
  char *buf = malloc((size_t)n + 1);
  if (buf == NULL) {
    va_end(ap2);
    return -1;
  }
  vsnprintf(buf, (size_t)n + 1, fmt, ap2);
  va_end(ap2);
  int rc = strlist_push(list, buf);
  free(buf);
  return rc;
}

int strlist_contains(const StrList *list, const char *s) {
  for (size_t i = 0; i < list->count; i++)
    if (strcmp(list->items[i], s) == 0)
      return 1;
  return 0;
}

void strlist_free(StrList *list) {
  for (size_t i = 0; i < list->count; i++)
    free(list->items[i]);
  free(list->items);
  list->items = NULL;
  list->count = list->cap = 0;
}

static int has_suffix(const char *name, const char *suffix) {
  size_t n = strlen(name), s = strlen(suffix);
  return n > s && strcmp(name + n - s, suffix) == 0;
}

static int scan(const char *dir, const char *const *suffixes, StrList *out,
                int depth) {
  if (depth > MAX_DEPTH) {
    fprintf(stderr, "forge: directory tree too deep at '%s'\n", dir);
    return -1;
  }

  DIR *d = opendir(dir);
  if (d == NULL) {
    fprintf(stderr, "forge: cannot open directory '%s': %s\n", dir,
            strerror(errno));
    return -1;
  }

  int rc = 0;
  size_t dirlen = strlen(dir);
  int slash = dirlen > 0 && dir[dirlen - 1] == '/';
  struct dirent *entry;

  while (rc == 0 && (entry = readdir(d)) != NULL) {
    if (entry->d_name[0] == '.')
      continue; // ".", "..", and hidden files.

    char path[FORGE_PATH_MAX];
    int n = snprintf(path, sizeof(path), "%s%s%s", dir, slash ? "" : "/",
                     entry->d_name);
    if (n < 0 || (size_t)n >= sizeof(path)) {
      fprintf(stderr, "forge: path too long under '%s'\n", dir);
      rc = -1;
      break;
    }

    struct stat st;
    if (lstat(path, &st) != 0) // lstat: never follow symlinks (no loops).
      continue;

    if (S_ISDIR(st.st_mode)) {
      rc = scan(path, suffixes, out, depth + 1);
    } else if (S_ISREG(st.st_mode)) {
      for (const char *const *s = suffixes; *s; s++) {
        if (has_suffix(entry->d_name, *s)) {
          if (strlist_push(out, path) != 0) {
            fprintf(stderr, "forge: out of memory\n");
            rc = -1;
          }
          break;
        }
      }
    }
  }

  closedir(d);
  return rc;
}

static int cmp_str(const void *a, const void *b) {
  return strcmp(*(char *const *)a, *(char *const *)b);
}

int fs_find_files(const char *dir, const char *const *suffixes, StrList *out) {
  if (scan(dir, suffixes, out, 0) != 0)
    return -1;
  if (out->count > 1)
    qsort(out->items, out->count, sizeof(char *), cmp_str);
  return 0;
}

int fs_find_c_files(const char *dir, StrList *out) {
  static const char *const suffixes[] = {".c", NULL};
  return fs_find_files(dir, suffixes, out);
}

char *fs_read_all(const char *path) {
  FILE *f = fopen(path, "rb");
  if (f == NULL)
    return NULL;
  size_t cap = 4096, len = 0;
  char *buf = malloc(cap);
  while (buf != NULL) {
    size_t got = fread(buf + len, 1, cap - len - 1, f);
    len += got;
    if (got == 0 || feof(f))
      break;
    if (len + 1 >= cap) {
      cap *= 2;
      char *bigger = realloc(buf, cap);
      if (bigger == NULL) {
        free(buf);
        buf = NULL;
        break;
      }
      buf = bigger;
    }
  }
  int err = ferror(f);
  fclose(f);
  if (buf == NULL)
    return NULL;
  if (err) {
    free(buf);
    return NULL;
  }
  buf[len] = '\0';
  return buf;
}

int fs_write_all(const char *path, const char *data) {
  // mkstemp creates a fresh, unpredictable file (O_EXCL), so a planted
  // symlink or pre-existing ".tmp" file is never written through.
  char tmp[FORGE_PATH_MAX + 16];
  if (snprintf(tmp, sizeof(tmp), "%s.XXXXXX", path) >= (int)sizeof(tmp))
    return -1;
  int fd = mkstemp(tmp);
  if (fd < 0)
    return -1;
  FILE *f = fdopen(fd, "wb");
  if (f == NULL) {
    close(fd);
    unlink(tmp);
    return -1;
  }
  int ok = fputs(data, f) >= 0;
  if (fclose(f) != 0)
    ok = 0;
  // mkstemp creates 0600; match a normal file's default permissions.
  mode_t um = umask(0);
  umask(um);
  if (ok && chmod(tmp, 0666 & ~um) != 0)
    ok = 0;
  if (!ok || rename(tmp, path) != 0) {
    unlink(tmp);
    return -1;
  }
  return 0;
}

static int remove_cb(const char *path, const struct stat *st, int flag,
                     struct FTW *ftw) {
  (void)st;
  (void)flag;
  (void)ftw;
  return remove(path) != 0 && errno != ENOENT ? -1 : 0;
}

int fs_remove_tree(const char *path) {
  struct stat st;
  if (lstat(path, &st) != 0)
    return errno == ENOENT ? 0 : -1;
  if (!S_ISDIR(st.st_mode))
    return remove(path);
  return nftw(path, remove_cb, 32, FTW_DEPTH | FTW_PHYS);
}
