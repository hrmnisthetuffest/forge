#include "tools.h"
#include "color.h"

#include "fs.h"
#include "proc.h"

#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHUNK 64

static int collect(const ForgeConfig *cfg, const char *const *suffixes,
                   StrList *out) {
  char src_dir[FORGE_PATH_MAX];
  if (fs_kind(cfg->source) == FS_DIR)
    snprintf(src_dir, sizeof(src_dir), "%s", cfg->source);
  else
    fs_dir_of(cfg->source, src_dir);

  const char *dirs[] = {src_dir, "include", "tests"};
  for (size_t i = 0; i < 3; i++) {
    if (i > 0 && strcmp(dirs[i], src_dir) == 0)
      continue;
    if (fs_kind(dirs[i]) == FS_DIR && fs_find_files(dirs[i], suffixes, out) != 0)
      return -1;
  }
  return 0;
}

// Run `prefix... files...` in chunks so huge projects don't exceed ARG_MAX.
static int run_chunked(const char *const *prefix, size_t nprefix,
                       const StrList *files, const char *const *suffix,
                       size_t nsuffix) {
  int rc = 0;
  for (size_t at = 0; at < files->count; at += CHUNK) {
    size_t n = files->count - at < CHUNK ? files->count - at : CHUNK;
    char **av = malloc((nprefix + n + nsuffix + 1) * sizeof(char *));
    if (av == NULL)
      return 1;
    size_t k = 0;
    for (size_t i = 0; i < nprefix; i++)
      av[k++] = (char *)prefix[i];
    for (size_t i = 0; i < n; i++)
      av[k++] = files->items[at + i];
    for (size_t i = 0; i < nsuffix; i++)
      av[k++] = (char *)suffix[i];
    av[k] = NULL;
    if (proc_run(av) != 0)
      rc = 1;
    free(av);
  }
  return rc;
}

int tools_fmt(const ForgeConfig *cfg, int check_only) {
  char path[PATH_MAX];
  if (!proc_which("clang-format", path, sizeof(path))) {
    forge_err("forge: clang-format not found in PATH; install it (e.g. "
                    "the 'clang' package) to use 'forge fmt'\n");
    return 1;
  }
  static const char *const suffixes[] = {".c", ".h", NULL};
  StrList files = {0};
  if (collect(cfg, suffixes, &files) != 0) {
    strlist_free(&files);
    return 1;
  }
  if (files.count == 0) {
    forge_err("forge: no .c or .h files to format\n");
    strlist_free(&files);
    return 0;
  }

  const char *check[] = {"clang-format", "--style=file", "--fallback-style=LLVM",
                         "--dry-run", "--Werror"};
  const char *fix[] = {"clang-format", "--style=file", "--fallback-style=LLVM",
                       "-i"};
  int rc = check_only ? run_chunked(check, 5, &files, NULL, 0)
                      : run_chunked(fix, 4, &files, NULL, 0);
  fprintf(stderr, "%s %zu file%s: %s\n", check_only ? "Checked" : "Formatted",
          files.count, files.count == 1 ? "" : "s",
          rc == 0 ? "ok" : (check_only ? "formatting differences found" : "failed"));
  strlist_free(&files);
  return rc;
}

int tools_lint(const ForgeConfig *cfg, const BuildOpts *opts) {
  int rc = 0;

  fprintf(stderr, "== compiler warnings ==\n");
  BuildOpts strict = *opts;
  strict.force_check_flags = 1;
  if (build_check(cfg, &strict) != 0)
    rc = 1;

  static const char *const csuffix[] = {".c", NULL};
  StrList files = {0};
  char src_dir[FORGE_PATH_MAX];
  if (fs_kind(cfg->source) == FS_DIR)
    snprintf(src_dir, sizeof(src_dir), "%s", cfg->source);
  else
    fs_dir_of(cfg->source, src_dir);
  if (fs_kind(cfg->source) == FS_DIR)
    fs_find_files(cfg->source, csuffix, &files);
  else
    strlist_push(&files, cfg->source);

  StrList flags = {0};
  strlist_pushf(&flags, "-I%s", src_dir);
  if (fs_kind("include") == FS_DIR)
    strlist_push(&flags, "-Iinclude");
  for (size_t i = 0; i < cfg->include_dirs.count; i++)
    strlist_pushf(&flags, "-I%s", cfg->include_dirs.items[i]);
  for (size_t i = 0; i < cfg->defines.count; i++)
    strlist_pushf(&flags, "-D%s", cfg->defines.items[i]);

  char path[PATH_MAX];
  fprintf(stderr, "== clang-tidy ==\n");
  if (proc_which("clang-tidy", path, sizeof(path))) {
    // Without a project .clang-tidy, clang-tidy enables no checks and errors.
    int has_cfg = fs_kind(".clang-tidy") == FS_FILE;
    const char *prefix[] = {"clang-tidy", "--quiet", "--checks=clang-analyzer-*,-clang-analyzer-security.insecureAPI.DeprecatedOrUnsafeBufferHandling"};
    // Compiler flags go after "--" so clang-tidy needs no compile database.
    size_t nflags = flags.count + 1;
    char **suffix = malloc((nflags + 1) * sizeof(char *));
    if (suffix) {
      suffix[0] = "--";
      for (size_t i = 0; i < flags.count; i++)
        suffix[i + 1] = flags.items[i];
      suffix[nflags] = NULL;
      if (run_chunked(prefix, has_cfg ? 2 : 3, &files, (const char *const *)suffix, nflags) != 0)
        rc = 1;
      free(suffix);
    }
  } else {
    fprintf(stderr, "  %sskipped: clang-tidy not installed%s\n", clr(stderr, 'y'), clr(stderr, '0'));
  }

  fprintf(stderr, "== cppcheck ==\n");
  if (proc_which("cppcheck", path, sizeof(path))) {
    const char *prefix[] = {"cppcheck", "--quiet", "--error-exitcode=1",
                            "--enable=warning,style"};
    if (run_chunked(prefix, 4, &files, NULL, 0) != 0)
      rc = 1;
  } else {
    fprintf(stderr, "  %sskipped: cppcheck not installed%s\n", clr(stderr, 'y'), clr(stderr, '0'));
  }

  strlist_free(&flags);
  strlist_free(&files);
  fprintf(stderr, "%sLint %s%s\n", clr(stderr, rc == 0 ? 'g' : 'r'),
          rc == 0 ? "passed" : "found problems", clr(stderr, '0'));
  return rc;
}
