#define _XOPEN_SOURCE 700
#include "project.h"

#include "cmake.h"
#include "fs.h"
#include "proc.h"

#include <ctype.h>
#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

// ------------------------------------------------------------ scaffolding

static int write_new_file(const char *path, const char *contents) {
  FILE *f = fopen(path, "wx");
  if (f == NULL) {
    if (errno == EEXIST) {
      fprintf(stderr, "  %s already exists, left untouched\n", path);
      return 0;
    }
    fprintf(stderr, "forge: cannot create %s: %s\n", path, strerror(errno));
    return -1;
  }
  int ok = fputs(contents, f) >= 0;
  if (fclose(f) != 0)
    ok = 0;
  if (!ok) {
    fprintf(stderr, "forge: failed to write %s\n", path);
    return -1;
  }
  fprintf(stderr, "  created %s\n", path);
  return 0;
}

static void c_ident(const char *name, char *out, size_t n, int upper) {
  size_t i = 0;
  for (; name[i] && i + 1 < n; i++) {
    unsigned char c = (unsigned char)name[i];
    c = isalnum(c) ? (unsigned char)(upper ? toupper(c) : c) : '_';
    out[i] = (char)c;
  }
  out[i] = '\0';
}

static int write_project(const char *name, int is_lib) {
  if (fs_kind("forge.ini") != FS_NONE) {
    fprintf(stderr, "forge: this is already a Forge project (forge.ini exists)\n");
    return 1;
  }

  if (fs_kind(".git") == FS_NONE) {
    char path[PATH_MAX];
    if (proc_which("git", path, sizeof(path))) {
      char *git[] = {"git", "init", "--quiet", NULL};
      if (proc_run(git) != 0)
        fprintf(stderr, "forge: 'git init' failed, continuing without git\n");
    } else {
      fprintf(stderr, "forge: git not found, skipping 'git init'\n");
    }
  }

  const char *dirs[] = {"src", "include", "tests", "build"};
  for (size_t i = 0; i < sizeof(dirs) / sizeof(dirs[0]); i++)
    if (fs_mkdir_p(dirs[i]) != 0)
      return 1;

  char ident[FORGE_NAME_MAX], guard[FORGE_NAME_MAX + 4], buf[2048], path[256];
  c_ident(name, ident, sizeof(ident), 0);
  c_ident(name, guard, sizeof(guard), 1);

  snprintf(buf, sizeof(buf),
           "[project]\n"
           "name = %s\n"
           "version = 0.1.0\n"
           "type = %s\n"
           "language = c\n"
           "\n"
           "[compiler]\n"
           "type = clang\n"
           "\n"
           "[build]\n"
           "source = src\n"
           "output = build/%s%s%s\n"
           "build_dir = build\n"
           "\n"
           "[profile.debug]\n"
           "cflags = -g -O0\n"
           "\n"
           "[profile.release]\n"
           "cflags = -O2 -DNDEBUG\n",
           name, is_lib ? "lib" : "bin", is_lib ? "lib" : "", name,
           is_lib ? ".a" : "");

  int rc = 0;
  if (is_lib) {
    snprintf(path, sizeof(path), "src/%s.c", name);
    char src[1024];
    snprintf(src, sizeof(src),
             "#include \"%s.h\"\n\nint %s_add(int a, int b) {\n  return a + b;\n}\n",
             name, ident);
    rc |= write_new_file(path, src);

    snprintf(path, sizeof(path), "include/%s.h", name);
    char hdr[1024];
    snprintf(hdr, sizeof(hdr),
             "#ifndef %s_H\n#define %s_H\n\nint %s_add(int a, int b);\n\n#endif\n",
             guard, guard, ident);
    rc |= write_new_file(path, hdr);

    snprintf(path, sizeof(path), "tests/test_%s.c", ident);
    char test[1024];
    snprintf(test, sizeof(test),
             "#include <stdio.h>\n#include \"%s.h\"\n\n"
             "int main(void) {\n"
             "  if (%s_add(2, 3) != 5) {\n"
             "    fprintf(stderr, \"%s_add(2, 3) != 5\\n\");\n"
             "    return 1;\n"
             "  }\n"
             "  return 0;\n"
             "}\n",
             name, ident, ident);
    rc |= write_new_file(path, test);
  } else {
    rc |= write_new_file("src/main.c",
                         "#include <stdio.h>\n\nint main() {\n"
                         "    printf(\"Hello World!\\n\");\n    return 0;\n}\n");
    rc |= write_new_file("tests/.gitkeep", "");
  }
  rc |= write_new_file(".gitignore", "build/\n.forge/\n");
  rc |= write_new_file("forge.ini", buf);
  return rc ? 1 : 0;
}

int project_new(const char *name, int is_lib) {
  if (!config_valid_name(name)) {
    fprintf(stderr,
            "forge: invalid project name '%s' (use letters, digits, '_' or '-', "
            "starting with a letter or '_', max %d characters)\n",
            name, FORGE_NAME_MAX - 1);
    return 1;
  }
  if (fs_kind(name) != FS_NONE) {
    fprintf(stderr, "forge: '%s' already exists; use 'forge init' inside it\n",
            name);
    return 1;
  }
  fprintf(stderr, "Creating %s project '%s'\n", is_lib ? "library" : "binary",
          name);
  if (fs_mkdir_p(name) != 0 || chdir(name) != 0) {
    fprintf(stderr, "forge: cannot create '%s'\n", name);
    return 1;
  }
  return write_project(name, is_lib);
}

int project_init(int is_lib) {
  char cwd[PATH_MAX];
  if (getcwd(cwd, sizeof(cwd)) == NULL) {
    fprintf(stderr, "forge: cannot determine current directory\n");
    return 1;
  }
  const char *base = strrchr(cwd, '/');
  base = base ? base + 1 : cwd;

  char name[FORGE_NAME_MAX];
  size_t n = 0;
  for (; base[n] && n + 2 < sizeof(name); n++) {
    unsigned char c = (unsigned char)base[n];
    name[n] = (isalnum(c) || c == '_' || c == '-') ? (char)c : '_';
  }
  name[n] = '\0';
  if (!config_valid_name(name)) { // e.g. starts with a digit, or empty.
    memmove(name + 1, name, strlen(name) + 1);
    name[0] = '_';
    if (!config_valid_name(name))
      strcpy(name, "project");
  }
  fprintf(stderr, "Initializing %s project '%s'\n", is_lib ? "library" : "binary",
          name);
  return write_project(name, is_lib);
}

// --------------------------------------------------------------- cleaning

static int is_within(const char *path, const char *dir) {
  size_t n = strlen(dir);
  return strncmp(path, dir, n) == 0 && (path[n] == '/' || path[n] == '\0');
}

/* Decide whether path (a directory we want to delete recursively) is safe.
 * Returns 1 = safe, 0 = absent (nothing to do), -1 = refused. */
static int check_dir_deletable(const ForgeConfig *cfg, const char *path) {
  char rp[PATH_MAX], cwd[PATH_MAX];
  if (realpath(path, rp) == NULL)
    return 0;
  if (realpath(".", cwd) == NULL)
    return -1;

  if (strcmp(rp, cwd) == 0 || !is_within(rp, cwd)) {
    fprintf(stderr, "forge: refusing to delete '%s': not strictly inside the "
                    "project\n", path);
    return -1;
  }
  const char *protect[] = {cfg->source, "include", "tests", "forge.ini", ".git"};
  for (size_t i = 0; i < sizeof(protect) / sizeof(protect[0]); i++) {
    char pp[PATH_MAX];
    if (realpath(protect[i], pp) != NULL && is_within(pp, rp)) {
      fprintf(stderr, "forge: refusing to delete '%s': it contains '%s'\n", path,
              protect[i]);
      return -1;
    }
  }
  return 1;
}

int project_remove_dir_checked(const ForgeConfig *cfg, const char *path) {
  int ok = check_dir_deletable(cfg, path);
  if (ok < 0)
    return -1;
  if (ok == 0)
    return 0;
  if (fs_remove_tree(path) != 0) {
    fprintf(stderr, "forge: could not remove '%s': %s\n", path, strerror(errno));
    return -1;
  }
  return 0;
}

static int remove_output_file(const char *path) {
  struct stat st;
  if (lstat(path, &st) != 0)
    return 0;
  size_t n = strlen(path);
  static const char *const keep[] = {".c", ".h", ".ini", ".md", ".lock", NULL};
  for (const char *const *k = keep; *k; k++) {
    size_t kl = strlen(*k);
    if (n >= kl && strcmp(path + n - kl, *k) == 0) {
      fprintf(stderr, "forge: refusing to delete '%s'\n", path);
      return -1;
    }
  }
  if (!S_ISREG(st.st_mode) && !S_ISLNK(st.st_mode)) {
    fprintf(stderr, "forge: '%s' is not a regular file, not deleting\n", path);
    return -1;
  }
  char dir[FORGE_PATH_MAX], rdir[PATH_MAX], cwd[PATH_MAX];
  fs_dir_of(path, dir);
  if (realpath(dir, rdir) == NULL || realpath(".", cwd) == NULL ||
      !is_within(rdir, cwd)) {
    fprintf(stderr, "forge: refusing to delete '%s': outside the project\n", path);
    return -1;
  }
  return unlink(path) == 0 ? 0 : -1;
}

int project_clean_profile(const ForgeConfig *cfg, int profile) {
  char dir[FORGE_PATH_MAX + 16];
  snprintf(dir, sizeof(dir), "%s/%s", cfg->build_dir, PROFILE_NAMES[profile]);
  return project_remove_dir_checked(cfg, dir) == 0 ? 0 : 1;
}

int project_clean(const ForgeConfig *cfg, int all) {
  int rc = 0;
  if (all) {
    rc |= project_remove_dir_checked(cfg, cfg->build_dir) != 0;
    rc |= project_remove_dir_checked(cfg, ".forge") != 0;
  } else {
    for (int p = 0; p < 2; p++)
      rc |= project_clean_profile(cfg, p);
    char link[FORGE_PATH_MAX + 16];
    snprintf(link, sizeof(link), "%s/link", cfg->build_dir);
    rc |= project_remove_dir_checked(cfg, link) != 0;
    snprintf(link, sizeof(link), "%s/cmake", cfg->build_dir); // CMake build trees
    rc |= project_remove_dir_checked(cfg, link) != 0;
    rc |= remove_output_file(cfg->output) != 0;
    for (size_t i = 0; i < cfg->ntargets; i++)
      rc |= remove_output_file(cfg->targets[i].output) != 0;
  }
  if (rc == 0)
    fprintf(stderr, "Cleaned%s.\n", all ? " (all)" : "");
  return rc ? 1 : 0;
}

// ------------------------------------------------------------------ info

static void print_list(const char *label, const StrList *l) {
  if (l->count == 0)
    return;
  printf("  %-13s", label);
  for (size_t i = 0; i < l->count; i++)
    printf(" %s", l->items[i]);
  putchar('\n');
}

int project_info(const ForgeConfig *cfg) {
  StrList srcs = {0};
  size_t nsrc = 0;
  if (fs_kind(cfg->source) == FS_DIR) {
    if (fs_find_c_files(cfg->source, &srcs) == 0)
      nsrc = srcs.count;
    strlist_free(&srcs);
  } else if (fs_kind(cfg->source) == FS_FILE) {
    nsrc = 1;
  }

  printf("%s %s (%s)\n", cfg->name, cfg->version, cfg->is_lib ? "library" : "binary");
  cmake_print_diagnostics(cfg);
  printf("  source       %s (%zu .c file%s)\n", cfg->source, nsrc,
         nsrc == 1 ? "" : "s");
  printf("  output       %s\n", cfg->output);
  printf("  build dir    %s\n", cfg->build_dir);
  print_list("cflags", &cfg->cflags);
  print_list("ldflags", &cfg->ldflags);
  print_list("include_dirs", &cfg->include_dirs);
  print_list("lib_dirs", &cfg->lib_dirs);
  print_list("libs", &cfg->libs);
  print_list("defines", &cfg->defines);
  for (int p = 0; p < 2; p++) {
    printf("  profile %s:", PROFILE_NAMES[p]);
    if (cfg->profile[p].has_cflags)
      for (size_t i = 0; i < cfg->profile[p].cflags.count; i++)
        printf(" %s", cfg->profile[p].cflags.items[i]);
    else
      printf(p == PROFILE_DEBUG ? " -g -O0 (default)" : " -O2 -DNDEBUG (default)");
    putchar('\n');
  }
  for (size_t i = 0; i < cfg->ntargets; i++)
    printf("  target       %s (main %s -> %s)\n", cfg->targets[i].name,
           cfg->targets[i].main, cfg->targets[i].output);
  for (size_t i = 0; i < cfg->ndeps; i++)
    printf("  dependency   %s (%s %s%s%s)\n", cfg->deps[i].name,
           cfg->deps[i].is_git ? "git" : "path", cfg->deps[i].loc,
           cfg->deps[i].ref[0] ? "#" : "", cfg->deps[i].ref);
  return 0;
}
