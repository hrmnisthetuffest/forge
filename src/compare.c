#define _XOPEN_SOURCE 700
#include "compare.h"
#include "color.h"

#include "cmake.h"
#include "fs.h"
#include "proc.h"
#include "project.h"

#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

typedef struct {
  const char *name;
  int ok;      // built successfully
  double secs; // clean build wall time
  long size;   // output size in bytes, -1 if unknown (CMake)
  int warnings;
} Result;

static double now(void) {
  struct timespec t;
  clock_gettime(CLOCK_MONOTONIC, &t);
  return (double)t.tv_sec + (double)t.tv_nsec / 1e9;
}

static int count_warnings(const char *path) {
  char *text = fs_read_all(path);
  int n = 0;
  for (const char *p = text; p && (p = strstr(p, "warning:")); p += 8)
    n++;
  free(text);
  return n;
}

static void measure(const ForgeConfig *base, const BuildOpts *o, const char *cc,
                    int use_cmake, Result *r) {
  memset(r, 0, sizeof(*r));
  r->name = cc;
  r->size = -1;

  ForgeConfig c = *base; // shallow copy: lists are shared, never freed here
  snprintf(c.compiler, sizeof(c.compiler), "%s", cc);
  if (snprintf(c.build_dir, sizeof(c.build_dir), "%s/compare/%s", base->build_dir, cc) >=
          (int)sizeof(c.build_dir) ||
      snprintf(c.output, sizeof(c.output), "%s/out", c.build_dir) >=
          (int)sizeof(c.output)) {
    forge_err("forge: build_dir too long for 'compare'\n");
    return;
  }
  const char *dir = c.build_dir, *out = c.output;
  if (project_remove_dir_checked(base, dir) != 0)
    return;
  c.ntargets = 0;

  // Capture the build's output (ours and its children's) to count warnings.
  char log[FORGE_PATH_MAX + 16];
  snprintf(log, sizeof(log), "%s/compare/%s.log", base->build_dir, cc);
  fs_mkdir_p(base->build_dir);
  char parent[FORGE_PATH_MAX + 16];
  snprintf(parent, sizeof(parent), "%s/compare", base->build_dir);
  fs_mkdir_p(parent);
  fflush(NULL);
  int so = dup(1), se = dup(2);
  unlink(log); // never write through a planted file or symlink
  int fd = open(log, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW, 0600);
  if (fd < 0 || so < 0 || se < 0) {
    forge_err("forge: cannot capture build output\n");
    return;
  }
  dup2(fd, 1);
  dup2(fd, 2);
  close(fd);

  BuildOpts bo = *o;
  bo.verbose = 0;
  double t0 = now();
  int rc = use_cmake ? cmake_build(&c, &bo) : build_project(&c, &bo, NULL);
  r->secs = now() - t0;

  fflush(NULL);
  dup2(so, 1);
  dup2(se, 2);
  close(so);
  close(se);

  r->ok = rc == 0;
  r->warnings = count_warnings(log);
  struct stat st;
  if (!use_cmake && stat(out, &st) == 0)
    r->size = (long)st.st_size;
  if (!r->ok) {
    char *text = fs_read_all(log);
    if (text) {
      size_t n = strlen(text);
      fprintf(stderr, "%s", n > 1500 ? text + n - 1500 : text);
      free(text);
    }
  }
  project_remove_dir_checked(base, dir);
  unlink(log);
}

int compare_compilers(const ForgeConfig *cfg, const BuildOpts *opts) {
  static const char *const names[] = {"clang", "gcc"};
  Result res[2];
  char path[PATH_MAX];
  int use_cmake = cmake_detected();
  int have = 0;

  fprintf(stderr, "Comparing compilers on a clean %s build (%s)...\n",
          PROFILE_NAMES[opts->profile], use_cmake ? "CMake" : "native");
  for (int i = 0; i < 2; i++) {
    if (!proc_which(names[i], path, sizeof(path))) {
      fprintf(stderr, "  %s%s: not installed, skipped%s\n", clr(stderr, 'y'), names[i], clr(stderr, '0'));
      continue;
    }
    fprintf(stderr, "  building with %s...\n", names[i]);
    measure(cfg, opts, names[i], use_cmake, &res[have]);
    have++;
  }
  if (have == 0) {
    forge_err("forge: neither clang nor gcc is installed\n");
    return 1;
  }
  char scratch[FORGE_PATH_MAX + 16];
  snprintf(scratch, sizeof(scratch), "%s/compare", cfg->build_dir);
  project_remove_dir_checked(cfg, scratch);

  printf("\n%-8s %-8s %10s %12s %9s\n", "compiler", "status", "build time", "binary size",
         "warnings");
  for (int i = 0; i < have; i++) {
    printf("%-8s %s%-8s%s ", res[i].name, clr(stdout, res[i].ok ? 'g' : 'r'),
           res[i].ok ? "ok" : "FAILED", clr(stdout, '0'));
    if (!res[i].ok)
      printf("%10s %12s %9s\n", "-", "-", "-");
    else {
      printf("%s%9.2fs%s ", clr(stdout, 't'), res[i].secs, clr(stdout, '0'));
      if (res[i].size >= 0)
        printf("%10ld B ", res[i].size);
      else
        printf("%12s ", "n/a");
      printf("%9d\n", res[i].warnings);
    }
  }

  if (have < 2) {
    printf("\nOnly %s is available, so there is nothing to compare.\n", res[0].name);
    return res[0].ok ? 0 : 1;
  }
  if (!res[0].ok || !res[1].ok) {
    const Result *w = res[0].ok ? &res[0] : (res[1].ok ? &res[1] : NULL);
    if (w)
      printf("\n%sRecommendation: %s (the other compiler failed to build this project).%s\n",
             clr(stdout, 'g'), w->name, clr(stdout, '0'));
    else
      printf("\n%sBoth compilers failed to build this project.%s\n", clr(stdout, 'r'), clr(stdout, '0'));
    return w ? 0 : 1;
  }

  // One point per metric (lower is better); ties give no point. A time
  // difference under 5% counts as a tie because single runs are noisy.
  int score[2] = {0, 0};
  const char *why[2][3] = {{0}};
  int nw[2] = {0, 0};
  if (res[0].secs < res[1].secs * 0.95)
    why[0][nw[0]++] = "faster build", score[0]++;
  else if (res[1].secs < res[0].secs * 0.95)
    why[1][nw[1]++] = "faster build", score[1]++;
  if (res[0].size >= 0 && res[0].size < res[1].size)
    why[0][nw[0]++] = "smaller binary", score[0]++;
  else if (res[1].size >= 0 && res[1].size < res[0].size)
    why[1][nw[1]++] = "smaller binary", score[1]++;
  if (res[0].warnings < res[1].warnings)
    why[0][nw[0]++] = "fewer warnings", score[0]++;
  else if (res[1].warnings < res[0].warnings)
    why[1][nw[1]++] = "fewer warnings", score[1]++;

  if (score[0] == score[1]) {
    printf("\n%sNo clear winner: both compilers are about equal. Keep your current "
           "choice (%s).%s\n", clr(stdout, 'y'), cfg->compiler, clr(stdout, '0'));
    return 0;
  }
  int w = score[0] > score[1] ? 0 : 1;
  printf("\n%sRecommendation: %s (", clr(stdout, 'g'), res[w].name);
  for (int i = 0; i < nw[w]; i++)
    printf("%s%s", i ? ", " : "", why[w][i]);
  printf(")%s\nSet it with:  [compiler]\n              type = %s\n", clr(stdout, '0'),
         res[w].name);
  printf("Note: one clean build each; run-time speed of the program is not measured.\n");
  return 0;
}
