#define _XOPEN_SOURCE 700
#include "cmake.h"
#include "color.h"

#include "fs.h"
#include "proc.h"

#include <dirent.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>

int cmake_detected(void) { return fs_kind("CMakeLists.txt") == FS_FILE; }

// Value of "KEY:TYPE=value" in a CMakeCache.txt, or 0 if absent.
static int cache_get(const char *cache, const char *key, char *out, size_t cap) {
  size_t kl = strlen(key);
  for (const char *p = cache; *p;) {
    const char *eol = strchr(p, '\n');
    size_t len = eol ? (size_t)(eol - p) : strlen(p);
    if (strncmp(p, key, kl) == 0 && p[kl] == ':') {
      const char *eq = memchr(p, '=', len);
      if (eq) {
        size_t n = len - (size_t)(eq + 1 - p);
        if (n >= cap)
          n = cap - 1;
        memcpy(out, eq + 1, n);
        out[n] = '\0';
        return 1;
      }
    }
    p += len + (eol ? 1 : 0);
  }
  return 0;
}

static int same_file(const char *a, const char *b) {
  char ra[PATH_MAX], rb[PATH_MAX];
  if (!realpath(a, ra) || !realpath(b, rb))
    return strcmp(a, b) == 0;
  return strcmp(ra, rb) == 0;
}

// clang -> clang++, gcc -> g++; anything else (legacy custom compiler): none.
static const char *cxx_for(const char *cc) {
  if (strcmp(cc, "clang") == 0)
    return "clang++";
  if (strcmp(cc, "gcc") == 0)
    return "g++";
  return NULL;
}

// proc_run needs a NULL-terminated vector; StrList is not.
static int run_list(const StrList *l) {
  char **av = malloc((l->count + 1) * sizeof(char *));
  if (!av)
    return -1;
  memcpy(av, l->items, l->count * sizeof(char *));
  av[l->count] = NULL;
  int r = proc_run(av);
  free(av);
  return r;
}

int cmake_build(const ForgeConfig *cfg, const BuildOpts *o) {
  char cmake[PATH_MAX], cc[PATH_MAX], cxx[PATH_MAX] = "";
  if (!proc_which("cmake", cmake, sizeof(cmake))) {
    forge_err("forge: CMakeLists.txt found, but 'cmake' is not installed.\n"
                    "       Install it (e.g. 'sudo pacman -S cmake', 'sudo apt install "
                    "cmake' or 'brew install cmake') and try again.\n");
    return 1;
  }
  if (cfg->compiler[0] == '-' || cfg->compiler[0] == '\0' ||
      cfg->build_dir[0] == '-' || cfg->build_dir[0] == '\0') {
    forge_err("forge: invalid compiler or build_dir in forge.ini\n");
    return 1;
  }
  if (!proc_which(cfg->compiler, cc, sizeof(cc))) {
    forge_err(
            "forge: compiler '%s' not found in PATH (%s).\n"
            "       Install it, or choose another with [compiler] type = clang|gcc "
            "in forge.ini.\n",
            cfg->compiler,
            cfg->compiler_set ? "selected in forge.ini" : "clang is Forge's default");
    return 1;
  }
  const char *cxxname = cxx_for(cfg->compiler);
  if (cxxname && !proc_which(cxxname, cxx, sizeof(cxx)))
    cxx[0] = '\0'; // C++ compiler absent: fine for C-only projects.

  char bdir[PATH_MAX];
  if (snprintf(bdir, sizeof(bdir), "%s/cmake/%s", cfg->build_dir,
               PROFILE_NAMES[o->profile]) >= (int)sizeof(bdir)) {
    forge_err("forge: build_dir too long\n");
    return 1;
  }
  char cache_path[PATH_MAX + 20];
  snprintf(cache_path, sizeof(cache_path), "%s/CMakeCache.txt", bdir);

  char *cache = fs_read_all(cache_path);
  if (cache) {
    // CMake caches the compiler: refuse to reuse a directory configured for
    // another one rather than silently building with the wrong compiler.
    char old[PATH_MAX];
    if (cache_get(cache, "CMAKE_C_COMPILER", old, sizeof(old)) &&
        !same_file(old, cc)) {
      forge_err(
              "forge: %s was configured with %s, but forge.ini selects %s (%s).\n"
              "       CMake cannot change compiler in an existing build directory.\n"
              "       Run 'forge clean' (or delete %s) and build again, or set the "
              "compiler back in forge.ini.\n",
              bdir, old, cfg->compiler, cc, bdir);
      free(cache);
      return 1;
    }
    free(cache);
  }

  StrList argv = {0};
  int rc = 1;
  char jobs[16];

  if (!cache) { // First configure for this profile.
    char ninja[PATH_MAX], make[PATH_MAX];
    int ok = strlist_push(&argv, "cmake") == 0 && strlist_push(&argv, "-S") == 0 &&
         strlist_push(&argv, ".") == 0 && strlist_push(&argv, "-B") == 0 &&
         strlist_push(&argv, bdir) == 0;
    if (ok && proc_which("ninja", ninja, sizeof(ninja)))
      ok = strlist_push(&argv, "-G") == 0 && strlist_push(&argv, "Ninja") == 0;
    else if (ok && proc_which("make", make, sizeof(make)))
      ok = strlist_push(&argv, "-G") == 0 && strlist_push(&argv, "Unix Makefiles") == 0;
    // else: let CMake choose its own default generator.
    ok = ok && strlist_pushf(&argv, "-DCMAKE_C_COMPILER=%s", cc) == 0 &&
         strlist_pushf(&argv, "-DCMAKE_BUILD_TYPE=%s",
                       o->profile == PROFILE_RELEASE ? "Release" : "Debug") == 0;
    // Via the environment, not -D: CMake warns about an unused -D for C-only projects.
    if (ok && cxx[0])
      setenv("CXX", cxx, 1);
    if (!ok) {
      forge_err("forge: out of memory\n");
      goto done;
    }
    if (!o->quiet)
      fprintf(stderr, "%sConfiguring CMake project (%s, %s)%s\n", clr(stderr, 'y'),
              cfg->compiler, PROFILE_NAMES[o->profile], clr(stderr, '0'));
    if (o->verbose) {
      for (size_t i = 0; i < argv.count; i++)
        fprintf(stderr, "%s%s", i ? " " : "      ", argv.items[i]);
      fputc('\n', stderr);
    }
    int r = run_list(&argv);
    if (r != 0) {
      forge_err("forge: CMake configuration failed (exit %d)\n", r);
      goto done;
    }
    strlist_free(&argv);
    argv = (StrList){0};
  }

  int ok = strlist_push(&argv, "cmake") == 0 && strlist_push(&argv, "--build") == 0 &&
           strlist_push(&argv, bdir) == 0;
  if (ok && o->jobs > 0) {
    snprintf(jobs, sizeof(jobs), "%d", o->jobs);
    ok = strlist_push(&argv, "-j") == 0 && strlist_push(&argv, jobs) == 0;
  }
  if (ok && o->verbose)
    ok = strlist_push(&argv, "--verbose") == 0;
  if (!ok) {
    forge_err("forge: out of memory\n");
    goto done;
  }
  if (!o->quiet)
    fprintf(stderr, "%sBuilding with CMake in %s%s\n", clr(stderr, 'y'), bdir, clr(stderr, '0'));
  struct timespec t0, t1;
  clock_gettime(CLOCK_MONOTONIC, &t0);
  int r = run_list(&argv);
  clock_gettime(CLOCK_MONOTONIC, &t1);
  if (r != 0) {
    forge_err("forge: CMake build failed (exit %d)\n", r);
    goto done;
  }
  if (!o->quiet)
    fprintf(stderr, "%sBuild finished%s [%s] in %s%.3fs%s (CMake)\n", clr(stderr, 'g'),
            clr(stderr, '0'), PROFILE_NAMES[o->profile], clr(stderr, 't'),
            (double)(t1.tv_sec - t0.tv_sec) + (double)(t1.tv_nsec - t0.tv_nsec) / 1e9, clr(stderr, '0'));
  rc = 0;

done:
  strlist_free(&argv);
  return rc;
}

// Locate the program a CMake build produced: an executable file directly in the
// build tree. Prefers the one named after the project.
// shortcut: top level of the tree only (no CMake File API), so executables that
// CMake places in subdirectories (RUNTIME_OUTPUT_DIRECTORY) are not found.
int cmake_find_exe(const ForgeConfig *cfg, const BuildOpts *o, char *out, size_t cap) {
  char bdir[PATH_MAX];
  if (snprintf(bdir, sizeof(bdir), "%s/cmake/%s", cfg->build_dir,
               PROFILE_NAMES[o->profile]) >= (int)sizeof(bdir))
    return -1;
  DIR *d = opendir(bdir);
  if (!d) {
    forge_err("forge: cannot open %s\n", bdir);
    return -1;
  }
  StrList found = {0};
  const char *pick = NULL;
  for (struct dirent *e; (e = readdir(d));) {
    if (e->d_name[0] == '.')
      continue;
    char p[PATH_MAX + 300];
    struct stat st;
    if (snprintf(p, sizeof(p), "%s/%s", bdir, e->d_name) >= (int)sizeof(p) ||
        stat(p, &st) != 0 || !S_ISREG(st.st_mode) || !(st.st_mode & 0111) ||
        strstr(e->d_name, ".so") || strstr(e->d_name, ".dylib") ||
        strstr(e->d_name, ".a") == e->d_name + strlen(e->d_name) - 2 ||
        strstr(e->d_name, ".cmake") || strstr(e->d_name, ".sh"))
      continue;
    strlist_push(&found, p);
  }
  closedir(d);
  for (size_t i = 0; i < found.count; i++) {
    const char *base = strrchr(found.items[i], '/') + 1;
    if (strcmp(base, cfg->name) == 0)
      pick = found.items[i];
  }
  if (!pick && found.count == 1)
    pick = found.items[0];
  int rc = -1;
  if (pick && snprintf(out, cap, "%s", pick) < (int)cap)
    rc = 0;
  else if (!pick && found.count == 0)
    forge_err("forge: no executable found in %s (is this a library?)\n", bdir);
  else if (!pick) {
    forge_err("forge: several executables in %s; name the project after the one to run:\n", bdir);
    for (size_t i = 0; i < found.count; i++)
      fprintf(stderr, "  %s\n", found.items[i]);
  }
  strlist_free(&found);
  return rc;
}

static void print_tool(const char *label, const char *tool, int flag_v) {
  char path[PATH_MAX], out[256];
  if (!proc_which(tool, path, sizeof(path))) {
    printf("  %-12s not found\n", label);
    return;
  }
  char *const argv[] = {(char *)tool, (char *)(flag_v ? "-v" : "--version"), NULL};
  out[0] = '\0';
  proc_capture(argv, out, sizeof(out), 1);
  char *nl = strchr(out, '\n');
  if (nl)
    *nl = '\0';
  printf("  %-12s %s (%s)\n", label, out[0] ? out : "version unknown", path);
}

void cmake_print_diagnostics(const ForgeConfig *cfg) {
  char path[PATH_MAX];
  printf("  build system %s\n", cmake_detected() ? "CMake (CMakeLists.txt found)"
                                                  : "native (Forge)");
  printf("  selected cc  %s%s%s\n", cfg->compiler,
         cfg->compiler_set ? "" : " (default)",
         proc_which(cfg->compiler, path, sizeof(path)) ? "" : " - NOT INSTALLED");
  print_tool("clang", "clang", 0);
  print_tool("gcc", "gcc", 0);
  print_tool("cmake", "cmake", 0);
  print_tool("ninja", "ninja", 0);
}
