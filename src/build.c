#define _XOPEN_SOURCE 700
#include "build.h"
#include "color.h"

#include "deps.h"
#include "fs.h"
#include "project.h"
#include "proc.h"

#include <ftw.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

typedef struct {
  const ForgeConfig *cfg;
  const BuildOpts *o;
  char cc_id[PATH_MAX + 32]; // Resolved compiler path + mtime.
  StrList flags;             // Compile flags (between compiler and -c).
  StrList link_pre;          // Linker flags that precede the objects.
  StrList link_post;         // -L, archives and -l flags after the objects.
  StrList archives;          // Dependency archives (link inputs).
  char prof_dir[FORGE_PATH_MAX];
  int jobs;
  DepInfo deps;
  char root[FORGE_PATH_MAX]; // Source directory (for -I and object names).
  int dir_mode;
  size_t compiled, fresh;
} Ctx;

typedef struct {
  StrList argv;
  char *src, *obj, *depf, *stamp, *want;
} Job;

static double seconds_since(const struct timespec *start) {
  struct timespec now;
  clock_gettime(CLOCK_MONOTONIC, &now);
  return (now.tv_sec - start->tv_sec) +
         (now.tv_nsec - start->tv_nsec) / 1000000000.0;
}

static char **argv_ptr(StrList *l) {
  if (l->count == l->cap) {
    size_t cap = l->cap ? l->cap * 2 : 16;
    char **items = realloc(l->items, cap * sizeof(char *));
    if (items == NULL)
      return NULL;
    l->items = items;
    l->cap = cap;
  }
  l->items[l->count] = NULL;
  return l->items;
}

static const char *norm(const char *p) {
  while (p[0] == '.' && p[1] == '/')
    p += 2;
  return p;
}

static int same_path(const char *a, const char *b) {
  return strcmp(norm(a), norm(b)) == 0;
}

static void info(const Ctx *c, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
#include <stdarg.h>
static void info(const Ctx *c, const char *fmt, ...) {
  if (c->o->quiet)
    return;
  va_list ap;
  va_start(ap, fmt);
  vfprintf(stderr, fmt, ap);
  va_end(ap);
}

const char *build_output_path(const ForgeConfig *cfg, const char *target) {
  if (target) {
    for (size_t i = 0; i < cfg->ntargets; i++)
      if (strcmp(cfg->targets[i].name, target) == 0)
        return cfg->targets[i].output;
    return NULL;
  }
  return cfg->output;
}

static int add_prefixed(StrList *out, const char *prefix, const StrList *in) {
  for (size_t i = 0; i < in->count; i++)
    if (strlist_pushf(out, "%s%s", prefix, in->items[i]) != 0)
      return -1;
  return 0;
}

static int add_all(StrList *out, const StrList *in) {
  for (size_t i = 0; i < in->count; i++)
    if (strlist_push(out, in->items[i]) != 0)
      return -1;
  return 0;
}

static void ctx_free(Ctx *c) {
  strlist_free(&c->flags);
  strlist_free(&c->link_pre);
  strlist_free(&c->link_post);
  strlist_free(&c->archives);
  depinfo_free(&c->deps);
}

static int ctx_init(Ctx *c, const ForgeConfig *cfg, const BuildOpts *o) {
  memset(c, 0, sizeof(*c));
  c->cfg = cfg;
  c->o = o;

  if (cfg->compiler[0] == '-' || cfg->compiler[0] == '\0' ||
      cfg->source[0] == '-' || cfg->source[0] == '\0' ||
      cfg->output[0] == '-' || cfg->output[0] == '\0' ||
      cfg->build_dir[0] == '-' || cfg->build_dir[0] == '\0') {
    forge_err("forge: invalid compiler, source, output or build_dir in "
                    "forge.ini\n");
    return -1;
  }

  char cc[PATH_MAX];
  if (!proc_which(cfg->compiler, cc, sizeof(cc))) {
    forge_err(
            "forge: compiler '%s' not found in PATH (%s).\n"
            "       Install it, or choose another with [compiler] type = clang|gcc "
            "in forge.ini.\n",
            cfg->compiler,
            cfg->compiler_set ? "selected in forge.ini" : "clang is Forge's default");
    return -1;
  }
  snprintf(c->cc_id, sizeof(c->cc_id), "%s %lld", cc, fs_mtime_ns(cc));

  if (snprintf(c->prof_dir, sizeof(c->prof_dir), "%s/%s", cfg->build_dir,
               PROFILE_NAMES[o->profile]) >= (int)sizeof(c->prof_dir)) {
    forge_err("forge: build_dir too long\n");
    return -1;
  }

  c->jobs = o->jobs > 0 ? o->jobs : cfg->jobs;
  if (c->jobs <= 0) {
    long n = sysconf(_SC_NPROCESSORS_ONLN);
    c->jobs = n > 0 ? (int)n : 1;
  }

  // Sources.
  FsKind kind = fs_kind(cfg->source);
  if (kind == FS_NONE) {
    forge_err("forge: source path '%s' does not exist\n", cfg->source);
    return -1;
  }
  c->dir_mode = kind == FS_DIR;
  if (strlen(cfg->source) >= sizeof(c->root)) {
    forge_err("forge: source path too long\n");
    return -1;
  }
  strcpy(c->root, cfg->source);
  size_t n = strlen(c->root);
  while (n > 1 && c->root[n - 1] == '/')
    c->root[--n] = '\0';
  if (!c->dir_mode) {
    if (n < 3 || strcmp(c->root + n - 2, ".c") != 0) {
      forge_err("forge: source '%s' is not a .c file or directory\n",
              cfg->source);
      return -1;
    }
  }

  // Dependencies first: their include paths and archives feed our flags.
  if (deps_prepare(cfg, o, &c->deps) != 0)
    return -1;

  const ProfileCfg *p = &cfg->profile[o->profile];
  int rc = 0;
  rc |= strlist_push(&c->flags, "-Wall");
  rc |= strlist_push(&c->flags, "-Wextra");
  if (o->force_check_flags) {
    rc |= strlist_push(&c->flags, "-Wpedantic");
    rc |= strlist_push(&c->flags, "-Wshadow");
    rc |= strlist_push(&c->flags, "-Wformat=2");
  }
  if (p->has_cflags) {
    rc |= add_all(&c->flags, &p->cflags);
  } else if (o->profile == PROFILE_DEBUG) {
    rc |= strlist_push(&c->flags, "-g");
    rc |= strlist_push(&c->flags, "-O0");
  } else {
    rc |= strlist_push(&c->flags, "-O2");
    rc |= strlist_push(&c->flags, "-DNDEBUG");
  }
  rc |= add_prefixed(&c->flags, "-D", &p->defines);
  rc |= add_all(&c->flags, &cfg->cflags);
  rc |= add_prefixed(&c->flags, "-D", &cfg->defines);
  if (c->dir_mode)
    rc |= strlist_pushf(&c->flags, "-I%s", c->root);
  else {
    char d[FORGE_PATH_MAX];
    fs_dir_of(c->root, d);
    rc |= strlist_pushf(&c->flags, "-I%s", d);
  }
  if (fs_kind("include") == FS_DIR && strcmp(c->root, "include") != 0)
    rc |= strlist_push(&c->flags, "-Iinclude");
  rc |= add_prefixed(&c->flags, "-I", &cfg->include_dirs);
  rc |= add_all(&c->flags, &c->deps.cflags);

  rc |= add_all(&c->link_pre, &cfg->ldflags);
  rc |= add_all(&c->link_pre, &p->ldflags);
  rc |= add_prefixed(&c->link_post, "-L", &cfg->lib_dirs);
  rc |= add_prefixed(&c->link_post, "-L", &c->deps.lib_dirs);
  for (size_t i = 0; i < c->deps.archives.count; i++) {
    rc |= strlist_push(&c->link_post, c->deps.archives.items[i]);
    rc |= strlist_push(&c->archives, c->deps.archives.items[i]);
  }
  rc |= add_prefixed(&c->link_post, "-l", &cfg->libs);
  rc |= add_prefixed(&c->link_post, "-l", &c->deps.libs);
  if (rc != 0) {
    forge_err("forge: out of memory\n");
    return -1;
  }
  return 0;
}

// ---------------------------------------------------------------- staleness

// True if any prerequisite named in the .d file is missing or newer than obj.
static int deps_stale(const char *depf, long long obj_mtime) {
  char *text = fs_read_all(depf);
  if (text == NULL)
    return 1; // Unknown dependencies: rebuild.

  int stale = 0;
  char *p = strchr(text, ':');
  if (p == NULL) {
    free(text);
    return 1;
  }
  p++;
  size_t cap = strlen(text) + 1;
  char *tok = malloc(cap);
  if (tok == NULL) {
    free(text);
    return 1;
  }

  while (*p && !stale) {
    while (*p == ' ' || *p == '\t' || (*p == '\\' && (p[1] == '\n' || p[1] == '\r')))
      p += (*p == '\\') ? (p[1] == '\r' && p[2] == '\n' ? 3 : 2) : 1;
    if (*p == '\0' || *p == '\n' || *p == '\r')
      break; // End of the first rule.
    size_t len = 0;
    while (*p && *p != ' ' && *p != '\t' && *p != '\n' && *p != '\r') {
      if (*p == '\\' && p[1] == ' ') {
        tok[len++] = ' ';
        p += 2;
      } else if (*p == '\\' && (p[1] == '\n' || p[1] == '\r')) {
        break; // Line continuation ends the token.
      } else if (*p == '$' && p[1] == '$') {
        tok[len++] = '$';
        p += 2;
      } else {
        tok[len++] = *p++;
      }
    }
    tok[len] = '\0';
    if (len > 0) {
      long long m = fs_mtime_ns(tok);
      if (m < 0 || m > obj_mtime)
        stale = 1; // A deleted header also forces a rebuild.
    }
  }
  free(tok);
  free(text);
  return stale;
}

static int needs_compile(const char *src, const char *obj, const char *depf,
                         const char *stamp, const char *want) {
  long long om = fs_mtime_ns(obj);
  if (om < 0)
    return 1;
  char *have = fs_read_all(stamp);
  int same = have != NULL && strcmp(have, want) == 0;
  free(have);
  if (!same)
    return 1; // Flags, compiler or configuration changed.
  if (fs_mtime_ns(src) > om)
    return 1;
  return deps_stale(depf, om);
}

// ----------------------------------------------------------------- jobs

static void job_free(Job *j) {
  strlist_free(&j->argv);
  free(j->src);
  free(j->obj);
  free(j->depf);
  free(j->stamp);
  free(j->want);
}

static char *join_argv(const char *id, const StrList *argv) {
  size_t len = strlen(id) + 2;
  for (size_t i = 0; i < argv->count; i++)
    len += strlen(argv->items[i]) + 1;
  char *s = malloc(len);
  if (s == NULL)
    return NULL;
  char *w = s + sprintf(s, "%s\n", id);
  for (size_t i = 0; i < argv->count; i++)
    w += sprintf(w, "%s\n", argv->items[i]);
  return s;
}

static void print_cmd(const StrList *argv) {
  for (size_t i = 0; i < argv->count; i++)
    fprintf(stderr, "%s%s", i ? " " : "      ", argv->items[i]);
  fputc('\n', stderr);
}

// Run all jobs with up to c->jobs in parallel. Returns the number of failures.
static int run_jobs(Ctx *c, Job *jobs, size_t n, const char *verb) {
  size_t maxj = (size_t)c->jobs;
  pid_t *pids = calloc(maxj, sizeof(pid_t));
  size_t *slot_job = calloc(maxj, sizeof(size_t));
  if (pids == NULL || slot_job == NULL) {
    free(pids);
    free(slot_job);
    forge_err("forge: out of memory\n");
    return 1;
  }

  size_t next = 0, running = 0;
  int failed = 0;
  while (next < n || running > 0) {
    while (!failed && next < n && running < maxj) {
      Job *j = &jobs[next];
      if (j->stamp)
        unlink(j->stamp); // An interrupted compile must not look valid.
      info(c, "  [%zu/%zu] %s %s\n", next + 1, n, verb, j->src);
      if (c->o->verbose && !c->o->quiet)
        print_cmd(&j->argv);
      char **av = argv_ptr(&j->argv);
      pid_t pid = av ? proc_spawn(av) : -1;
      if (pid < 0) {
        failed++;
        break;
      }
      for (size_t s = 0; s < maxj; s++) {
        if (pids[s] == 0) {
          pids[s] = pid;
          slot_job[s] = next;
          break;
        }
      }
      running++;
      next++;
    }
    if (running == 0)
      break;

    pid_t done = 0;
    int rc = proc_wait_any(&done);
    size_t s = 0;
    while (s < maxj && pids[s] != done)
      s++;
    if (done <= 0 || s == maxj) {
      failed++;
      break;
    }
    pids[s] = 0;
    running--;
    Job *j = &jobs[slot_job[s]];
    if (rc != 0) {
      failed++;
      forge_err("forge: failed to compile %s\n", j->src);
      if (j->obj)
        unlink(j->obj);
      if (j->depf)
        unlink(j->depf);
      if (j->stamp)
        unlink(j->stamp);
    } else if (j->stamp && fs_write_all(j->stamp, j->want) != 0) {
      forge_err("forge: cannot write %s\n", j->stamp);
      failed++;
    }
  }
  free(pids);
  free(slot_job);
  return failed;
}

// ----------------------------------------------------------- compilation

static const char *rel_name(const Ctx *c, const char *root, int dir_mode,
                            const char *src) {
  (void)c;
  if (dir_mode)
    return src + strlen(root) + 1;
  const char *slash = strrchr(src, '/');
  return slash ? slash + 1 : src;
}

// Object path for a source, as a malloc'd string.
static char *obj_path(const char *obj_root, const char *rel) {
  size_t len = strlen(obj_root) + strlen(rel) + 4;
  char *s = malloc(len);
  if (s)
    snprintf(s, len, "%s/%s.o", obj_root, rel);
  return s;
}

static int cmp_str(const void *a, const void *b) {
  return strcmp(*(char *const *)a, *(char *const *)b);
}

static const char *const *g_expected;
static size_t g_nexpected;
static size_t g_pruned;

static int prune_cb(const char *path, const struct stat *st, int flag,
                    struct FTW *ftw) {
  (void)st;
  if (flag == FTW_DP) {
    if (ftw->level > 0)
      rmdir(path); // Only succeeds when empty.
    return 0;
  }
  if (flag != FTW_F)
    return 0;
  size_t n = strlen(path);
  char base[FORGE_PATH_MAX * 2];
  if (n >= sizeof(base))
    return 0;
  strcpy(base, path);
  if (n > 8 && strcmp(base + n - 8, ".o.stamp") == 0)
    base[n - 6] = '\0';
  else if (n > 4 && strcmp(base + n - 4, ".o.d") == 0)
    base[n - 2] = '\0';
  else if (!(n > 2 && strcmp(base + n - 2, ".o") == 0))
    return 0;
  const char *key = base;
  if (bsearch(&key, g_expected, g_nexpected, sizeof(char *), cmp_str) == NULL) {
    if (unlink(path) == 0 && n > 2 && strcmp(path + n - 2, ".o") == 0)
      g_pruned++;
  }
  return 0;
}

// Remove objects (and their .d/.stamp files) whose source no longer exists.
static size_t prune_orphans(const char *obj_root, char **expected, size_t n) {
  if (fs_kind(obj_root) != FS_DIR)
    return 0;
  qsort(expected, n, sizeof(char *), cmp_str);
  g_expected = (const char *const *)expected;
  g_nexpected = n;
  g_pruned = 0;
  nftw(obj_root, prune_cb, 16, FTW_DEPTH | FTW_PHYS);
  return g_pruned;
}

/* Compile (or skip) every source. objs_out[i] is the object of srcs[i].
 * expected_all lists the object paths of every source of the project so that
 * orphan pruning never removes objects of sources we merely chose not to build.
 * Returns 0 on success. */
static int compile_sources(Ctx *c, const char *root, int dir_mode,
                           const char *obj_root, const StrList *srcs,
                           const StrList *all_srcs, StrList *objs_out) {
  size_t n = srcs->count;
  Job *jobs = calloc(n ? n : 1, sizeof(Job));
  size_t njobs = 0;
  int rc = 1;
  char **expected = calloc(all_srcs->count ? all_srcs->count : 1, sizeof(char *));
  if (jobs == NULL || expected == NULL) {
    forge_err("forge: out of memory\n");
    goto done;
  }
  for (size_t i = 0; i < all_srcs->count; i++) {
    expected[i] = obj_path(obj_root, rel_name(c, root, dir_mode, all_srcs->items[i]));
    if (expected[i] == NULL)
      goto done;
  }

  // Prune before creating directories: pruning also removes empty dirs.
  size_t pruned = prune_orphans(obj_root, expected, all_srcs->count);
  if (pruned > 0)
    info(c, "  removed %zu orphaned object%s\n", pruned, pruned == 1 ? "" : "s");

  for (size_t i = 0; i < n; i++) {
    const char *src = srcs->items[i];
    char *obj = obj_path(obj_root, rel_name(c, root, dir_mode, src));
    if (obj == NULL || strlen(obj) >= FORGE_PATH_MAX) {
      forge_err("forge: object path too long for %s\n", src);
      free(obj);
      goto done;
    }
    if (strlist_push(objs_out, obj) != 0) { // push copies; obj stays ours
      free(obj);
      goto done;
    }

    Job j;
    memset(&j, 0, sizeof(j));
    j.src = strdup(src);
    j.obj = obj; // job owns obj; objs_out holds its own copy
    size_t ol = strlen(obj);
    j.depf = malloc(ol + 3);
    j.stamp = malloc(ol + 7);
    if (!j.src || !j.obj || !j.depf || !j.stamp) {
      job_free(&j);
      goto done;
    }
    sprintf(j.depf, "%s.d", obj);
    sprintf(j.stamp, "%s.stamp", obj);

    int ok = strlist_push(&j.argv, c->cfg->compiler) == 0 &&
             add_all(&j.argv, &c->flags) == 0 &&
             strlist_push(&j.argv, "-MMD") == 0 &&
             strlist_push(&j.argv, "-MF") == 0 &&
             strlist_push(&j.argv, j.depf) == 0 &&
             strlist_push(&j.argv, "-c") == 0 && strlist_push(&j.argv, src) == 0 &&
             strlist_push(&j.argv, "-o") == 0 && strlist_push(&j.argv, obj) == 0;
    j.want = ok ? join_argv(c->cc_id, &j.argv) : NULL;
    if (!ok || j.want == NULL) {
      job_free(&j);
      goto done;
    }

    if (needs_compile(src, obj, j.depf, j.stamp, j.want)) {
      char d[FORGE_PATH_MAX];
      fs_dir_of(obj, d);
      if (fs_mkdir_p(d) != 0) {
        job_free(&j);
        goto done;
      }
      jobs[njobs++] = j;
    } else {
      c->fresh++;
      if (c->o->verbose)
        info(c, "  %sup to date%s %s\n", clr(stderr, 'y'), clr(stderr, '0'), src);
      job_free(&j);
    }
  }

  c->compiled += njobs;
  if (run_jobs(c, jobs, njobs, "Compiling") != 0)
    goto done;
  rc = 0;

done:
  for (size_t i = 0; i < njobs; i++)
    job_free(&jobs[i]);
  free(jobs);
  if (expected) {
    for (size_t i = 0; i < all_srcs->count; i++)
      free(expected[i]);
    free(expected);
  }
  return rc;
}

// -------------------------------------------------------------- linking

static void stamp_name(char *dst, size_t cap, const ForgeConfig *cfg,
                       const char *out) {
  size_t w = (size_t)snprintf(dst, cap, "%s/link/", cfg->build_dir);
  for (; *out && w + 8 < cap; out++)
    dst[w++] = (*out == '/') ? '_' : *out;
  strcpy(dst + w, ".stamp");
}

// Link objs into out (executable or static library). Returns 0 on success.
static int link_output(Ctx *c, const char *out, const StrList *objs,
                       int as_lib) {
  StrList argv = {0};
  int rc = 1;

  if (as_lib) {
    int ok = strlist_push(&argv, "ar") == 0 && strlist_push(&argv, "rcs") == 0 &&
             strlist_push(&argv, out) == 0 && add_all(&argv, objs) == 0;
    if (!ok)
      goto done;
  } else {
    int ok = strlist_push(&argv, c->cfg->compiler) == 0 &&
             add_all(&argv, &c->link_pre) == 0 && add_all(&argv, objs) == 0 &&
             add_all(&argv, &c->link_post) == 0 &&
             strlist_push(&argv, "-o") == 0 && strlist_push(&argv, out) == 0;
    if (!ok)
      goto done;
  }

  char *want = join_argv(c->cc_id, &argv);
  if (want == NULL)
    goto done;

  char stamp[FORGE_PATH_MAX * 2];
  stamp_name(stamp, sizeof(stamp), c->cfg, out);

  int relink = 0;
  long long om = fs_mtime_ns(out);
  char *have = fs_read_all(stamp);
  if (om < 0 || have == NULL || strcmp(have, want) != 0)
    relink = 1;
  free(have);
  for (size_t i = 0; i < objs->count && !relink; i++)
    if (fs_mtime_ns(objs->items[i]) > om)
      relink = 1;
  for (size_t i = 0; i < c->archives.count && !relink; i++)
    if (fs_mtime_ns(c->archives.items[i]) > om)
      relink = 1;

  if (!relink) {
    info(c, "  %sup to date%s %s\n", clr(stderr, 'y'), clr(stderr, '0'), out);
    free(want);
    rc = 0;
    goto done;
  }

  char d[FORGE_PATH_MAX];
  fs_dir_of(out, d);
  char sd[FORGE_PATH_MAX];
  fs_dir_of(stamp, sd);
  if (fs_mkdir_p(d) != 0 || fs_mkdir_p(sd) != 0) {
    free(want);
    goto done;
  }
  unlink(stamp);
  if (as_lib)
    unlink(out); // `ar rcs` would keep members of deleted sources.

  info(c, "  Linking %s\n", out);
  if (c->o->verbose && !c->o->quiet)
    print_cmd(&argv);
  char **av = argv_ptr(&argv);
  if (av == NULL || proc_run(av) != 0) {
    forge_err("forge: %s failed\n", as_lib ? "archiving" : "linking");
    unlink(out);
    free(want);
    goto done;
  }
  if (fs_write_all(stamp, want) != 0)
    forge_err("forge: warning: cannot write %s\n", stamp);
  free(want);
  rc = 0;

done:
  strlist_free(&argv);
  return rc;
}

// ------------------------------------------------------- source discovery

static int target_of(const ForgeConfig *cfg, const char *src) {
  for (size_t i = 0; i < cfg->ntargets; i++)
    if (same_path(cfg->targets[i].main, src))
      return (int)i;
  return -1;
}

// True if src is the program entry point (not shared with tests/libraries).
static int is_entry(const Ctx *c, const char *src) {
  const ForgeConfig *cfg = c->cfg;
  if (cfg->is_lib)
    return 0;
  if (cfg->ntargets > 0)
    return target_of(cfg, src) >= 0;
  char main_path[FORGE_PATH_MAX * 2];
  if (cfg->main_file[0])
    snprintf(main_path, sizeof(main_path), "%s", cfg->main_file);
  else
    snprintf(main_path, sizeof(main_path), "%s/main.c", c->root);
  return same_path(main_path, src);
}

static int discover(Ctx *c, StrList *srcs) {
  if (c->dir_mode) {
    if (fs_find_c_files(c->root, srcs) != 0)
      return -1;
  } else if (strlist_push(srcs, c->root) != 0) {
    forge_err("forge: out of memory\n");
    return -1;
  }
  if (srcs->count == 0) {
    forge_err("forge: no .c files found in '%s'\n", c->cfg->source);
    return -1;
  }
  if (!c->cfg->is_lib) {
    for (size_t t = 0; t < c->cfg->ntargets; t++) {
      int found = 0;
      for (size_t i = 0; i < srcs->count; i++)
        if (same_path(c->cfg->targets[t].main, srcs->items[i]))
          found = 1;
      if (!found) {
        forge_err("forge: target '%s': main file '%s' is not under '%s'\n",
                c->cfg->targets[t].name, c->cfg->targets[t].main,
                c->cfg->source);
        return -1;
      }
    }
  }
  return 0;
}

static void summary(const Ctx *c, const char *what, int ok,
                    const struct timespec *start) {
  fprintf(stderr, "%s%s %s%s [%s] in %s%.3fs%s (compiled %zu, %sup to date %zu%s)\n",
          clr(stderr, ok ? 'g' : 'r'), what, ok ? "finished" : "FAILED", clr(stderr, '0'),
          PROFILE_NAMES[c->o->profile], clr(stderr, 't'), seconds_since(start),
          clr(stderr, '0'), c->compiled, clr(stderr, 'y'), c->fresh, clr(stderr, '0'));
}

// ---------------------------------------------------------------- build

int build_project(const ForgeConfig *cfg, const BuildOpts *opts,
                  const char *only_target) {
  struct timespec start;
  clock_gettime(CLOCK_MONOTONIC, &start);

  int only = -1;
  if (only_target) {
    for (size_t i = 0; i < cfg->ntargets; i++)
      if (strcmp(cfg->targets[i].name, only_target) == 0)
        only = (int)i;
    if (only < 0) {
      forge_err("forge: no target named '%s'\n", only_target);
      return 1;
    }
  }

  if (opts->clean_first && project_clean_profile(cfg, opts->profile) != 0)
    return 1;

  Ctx c;
  int result = 1;
  StrList srcs = {0}, csrc = {0}, cobj = {0}, link_objs = {0};
  char obj_root[FORGE_PATH_MAX + 8];

  if (ctx_init(&c, cfg, opts) != 0) {
    ctx_free(&c);
    return 1;
  }
  if (discover(&c, &srcs) != 0)
    goto done;

  for (size_t i = 0; i < srcs.count; i++) {
    int t = cfg->is_lib ? -1 : target_of(cfg, srcs.items[i]);
    if (only < 0 || t < 0 || t == only)
      if (strlist_push(&csrc, srcs.items[i]) != 0)
        goto done;
  }

  snprintf(obj_root, sizeof(obj_root), "%s/obj", c.prof_dir);
  info(&c, "Building %s (%s, %zu source file%s)\n", cfg->name,
       PROFILE_NAMES[opts->profile], srcs.count, srcs.count == 1 ? "" : "s");
  if (compile_sources(&c, c.root, c.dir_mode, obj_root, &csrc, &srcs, &cobj) != 0)
    goto done;

  if (cfg->is_lib || cfg->ntargets == 0) {
    result = link_output(&c, cfg->output, &cobj, cfg->is_lib);
  } else {
    result = 0;
    for (size_t t = 0; t < cfg->ntargets && result == 0; t++) {
      if (only >= 0 && (int)t != only)
        continue;
      link_objs.count = 0;
      for (size_t i = 0; i < csrc.count; i++) {
        int owner = target_of(cfg, csrc.items[i]);
        if (owner < 0 || owner == (int)t) {
          // Borrow the pointer; link_objs does not own its strings here.
          if (link_objs.count == link_objs.cap) {
            size_t cap = link_objs.cap ? link_objs.cap * 2 : 16;
            char **grown = realloc(link_objs.items, cap * sizeof(char *));
            if (grown == NULL)
              goto done;
            link_objs.items = grown;
            link_objs.cap = cap;
          }
          link_objs.items[link_objs.count++] = cobj.items[i];
        }
      }
      result = link_output(&c, cfg->targets[t].output, &link_objs, 0);
    }
  }

done:
  summary(&c, "Build", result == 0, &start);
  free(link_objs.items); // Strings are borrowed from cobj.
  strlist_free(&srcs);
  strlist_free(&csrc);
  strlist_free(&cobj);
  ctx_free(&c);
  return result == 0 ? 0 : 1;
}

// ---------------------------------------------------------------- check

int build_check(const ForgeConfig *cfg, const BuildOpts *opts) {
  struct timespec start;
  clock_gettime(CLOCK_MONOTONIC, &start);

  Ctx c;
  StrList srcs = {0};
  Job *jobs = NULL;
  int result = 1;

  if (ctx_init(&c, cfg, opts) != 0) {
    ctx_free(&c);
    return 1;
  }
  if (discover(&c, &srcs) != 0)
    goto done;

  info(&c, "Checking %s (%zu source file%s)\n", cfg->name, srcs.count,
       srcs.count == 1 ? "" : "s");
  jobs = calloc(srcs.count, sizeof(Job));
  if (jobs == NULL)
    goto done;
  for (size_t i = 0; i < srcs.count; i++) {
    jobs[i].src = strdup(srcs.items[i]);
    int ok = jobs[i].src && strlist_push(&jobs[i].argv, cfg->compiler) == 0 &&
             add_all(&jobs[i].argv, &c.flags) == 0 &&
             strlist_push(&jobs[i].argv, "-fsyntax-only") == 0 &&
             strlist_push(&jobs[i].argv, srcs.items[i]) == 0;
    if (!ok)
      goto done;
  }
  c.compiled = srcs.count;
  result = run_jobs(&c, jobs, srcs.count, "Checking") == 0 ? 0 : 1;

done:
  if (jobs)
    for (size_t i = 0; i < srcs.count; i++)
      job_free(&jobs[i]);
  free(jobs);
  summary(&c, "Check", result == 0, &start);
  strlist_free(&srcs);
  ctx_free(&c);
  return result;
}

// ----------------------------------------------------------------- test

int build_test(const ForgeConfig *cfg, const BuildOpts *opts) {
  struct timespec start;
  clock_gettime(CLOCK_MONOTONIC, &start);

  Ctx c;
  int result = 1;
  StrList srcs = {0}, csrc = {0}, cobj = {0}, tsrc = {0}, tobj = {0};
  char obj_root[FORGE_PATH_MAX + 8], tobj_root[FORGE_PATH_MAX + 16];
  size_t passed = 0, failed = 0;

  if (fs_kind("tests") != FS_DIR) {
    forge_err("forge: no tests/ directory\n");
    return 0;
  }
  if (ctx_init(&c, cfg, opts) != 0) {
    ctx_free(&c);
    return 1;
  }
  if (discover(&c, &srcs) != 0)
    goto done;
  if (fs_find_c_files("tests", &tsrc) != 0)
    goto done;
  if (tsrc.count == 0) {
    forge_err("forge: no tests found in tests/\n");
    result = 0;
    goto done;
  }

  // Everything except program entry points is shared with the tests.
  for (size_t i = 0; i < srcs.count; i++)
    if (!is_entry(&c, srcs.items[i]) && strlist_push(&csrc, srcs.items[i]) != 0)
      goto done;

  snprintf(obj_root, sizeof(obj_root), "%s/obj", c.prof_dir);
  snprintf(tobj_root, sizeof(tobj_root), "%s/tests/obj", c.prof_dir);
  info(&c, "Testing %s (%s)\n", cfg->name, PROFILE_NAMES[opts->profile]);
  if (compile_sources(&c, c.root, c.dir_mode, obj_root, &csrc, &srcs, &cobj) != 0)
    goto done;
  if (compile_sources(&c, "tests", 1, tobj_root, &tsrc, &tsrc, &tobj) != 0)
    goto done;

  result = 0;
  for (size_t t = 0; t < tsrc.count; t++) {
    const char *rel = tsrc.items[t] + strlen("tests/");
    char bin[FORGE_PATH_MAX * 2];
    snprintf(bin, sizeof(bin), "%s/tests/bin/%s", c.prof_dir, rel);
    size_t bl = strlen(bin);
    if (bl > 2 && strcmp(bin + bl - 2, ".c") == 0)
      bin[bl - 2] = '\0';

    StrList objs = {0};
    int ok = strlist_push(&objs, tobj.items[t]) == 0 && add_all(&objs, &cobj) == 0;
    if (!ok || link_output(&c, bin, &objs, 0) != 0) {
      strlist_free(&objs);
      fprintf(stderr, "  %sFAIL%s  %s (could not build)\n", clr(stderr, 'r'), clr(stderr, '0'), tsrc.items[t]);
      failed++;
      result = 1;
      continue;
    }
    strlist_free(&objs);

    static char output[65536];
    char *run_argv[] = {bin, NULL};
    int rc = proc_capture(run_argv, output, sizeof(output), 1);
    if (rc == 0) {
      passed++;
      fprintf(stderr, "  %sok%s    %s\n", clr(stderr, 'g'), clr(stderr, '0'), tsrc.items[t]);
      if (opts->verbose && output[0])
        fprintf(stderr, "%s\n", output);
    } else {
      failed++;
      result = 1;
      fprintf(stderr, "  %sFAIL%s  %s (exit code %d)\n", clr(stderr, 'r'), clr(stderr, '0'), tsrc.items[t], rc);
      if (output[0])
        fprintf(stderr, "%s\n", output);
    }
  }
  fprintf(stderr, "\n%sTest result: %zu passed, %zu failed%s\n", clr(stderr, failed ? 'r' : 'g'), passed, failed, clr(stderr, '0'));

done:
  summary(&c, "Test", result == 0, &start);
  strlist_free(&srcs);
  strlist_free(&csrc);
  strlist_free(&cobj);
  strlist_free(&tsrc);
  strlist_free(&tobj);
  ctx_free(&c);
  return result;
}
