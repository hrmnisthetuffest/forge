#include "build.h"
#include "color.h"
#include "cmake.h"
#include "compare.h"
#include "config.h"
#include "deps.h"
#include "fs.h"
#include "proc.h"
#include "project.h"
#include "tools.h"
#ifdef FORGE_TUI
#include "tui.h"
#endif

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define FORGE_VERSION "1.0.0"

static int forge_argc;
static char **forge_argv;

static void usage(FILE *out) {
  fprintf(out,
          "Use: forge <command> [options]\n"
          "\n"
          "Projects:\n"
          "  init [--lib]             turn the current directory into a project\n"
          "  new [--bin|--lib] NAME   create a new project in ./NAME\n"
          "  info                     show the project configuration\n"
          "\n"
          "Build:\n"
          "  build [--debug|--release] [--verbose|--quiet] [--clean] [-j N]\n"
          "                           (uses CMake automatically if CMakeLists.txt exists)\n"
          "  run   [--debug|--release] [-- args...]\n"
          "  check                    syntax-check every source file\n"
          "  compare [--release]      build with clang and gcc, recommend the better one\n"
          "  clean [--all]            remove build artifacts\n"
          "  test  [--verbose]        build and run tests/*.c\n"
          "  target list | build NAME | run NAME [-- args...]\n"
          "\n"
          "Quality:\n"
          "  fmt [--check]            clang-format sources and headers\n"
          "  lint                     strict warnings, clang-tidy, cppcheck\n"
          "\n"
          "Dependencies:\n"
          "  add NAME SPEC            SPEC: path:DIR or git:URL[#ref]\n"
          "  remove NAME | update | deps | tree\n"
          "\n"
#ifdef FORGE_TUI
          "  tui                      interactive terminal menu\n"
#endif
          "  --help, --version\n");
}

typedef struct {
  BuildOpts build;
  int all, check, lib, bin, have_debug, have_release;
  int dashdash;           // Index of "--" (or argc).
  const char *positional[4];
  int npos;
} Args;

// Parse options in argv[start..]; options after "--" belong to the program.
static int parse_args(int argc, char *argv[], int start, Args *a) {
  memset(a, 0, sizeof(*a));
  a->build.profile = PROFILE_DEBUG;
  a->dashdash = argc;
  for (int i = start; i < argc; i++) {
    const char *s = argv[i];
    if (strcmp(s, "--") == 0) {
      a->dashdash = i;
      break;
    }
    if (strcmp(s, "--debug") == 0) {
      a->have_debug = 1;
      a->build.profile = PROFILE_DEBUG;
    } else if (strcmp(s, "--release") == 0) {
      a->have_release = 1;
      a->build.profile = PROFILE_RELEASE;
    } else if (strcmp(s, "--verbose") == 0 || strcmp(s, "-v") == 0) {
      a->build.verbose = 1;
    } else if (strcmp(s, "--quiet") == 0 || strcmp(s, "-q") == 0) {
      a->build.quiet = 1;
    } else if (strcmp(s, "--clean") == 0) {
      a->build.clean_first = 1;
    } else if (strcmp(s, "--all") == 0) {
      a->all = 1;
    } else if (strcmp(s, "--check") == 0) {
      a->check = 1;
    } else if (strcmp(s, "--lib") == 0) {
      a->lib = 1;
    } else if (strcmp(s, "--bin") == 0) {
      a->bin = 1;
    } else if (strcmp(s, "-j") == 0 || strcmp(s, "--jobs") == 0 ||
               strncmp(s, "-j", 2) == 0) {
      const char *num = s;
      if (strcmp(s, "-j") == 0 || strcmp(s, "--jobs") == 0) {
        if (i + 1 >= argc) {
          forge_err("forge: %s needs a number\n", s);
          return -1;
        }
        num = argv[++i];
      } else {
        num = s + 2;
      }
      char *end;
      long j = strtol(num, &end, 10);
      if (*num == '\0' || *end != '\0' || j < 1 || j > 256) {
        forge_err("forge: invalid job count '%s'\n", num);
        return -1;
      }
      a->build.jobs = (int)j;
    } else if (s[0] == '-') {
      forge_err("forge: unknown option '%s'\n", s);
      return -1;
    } else if (a->npos < 4) {
      a->positional[a->npos++] = s;
    }
  }
  if (a->have_debug && a->have_release) {
    forge_err("forge: --debug and --release cannot be combined\n");
    return -1;
  }
  if (a->build.verbose && a->build.quiet) {
    forge_err("forge: --verbose and --quiet cannot be combined\n");
    return -1;
  }
  if (a->lib && a->bin) {
    forge_err("forge: --bin and --lib cannot be combined\n");
    return -1;
  }
  return 0;
}

// Build, then run the target's executable with the arguments after "--".
static int run_program(const ForgeConfig *cfg, const Args *a, const char *target) {
  if (cfg->is_lib) {
    forge_err("forge: '%s' is a library and cannot be run\n", cfg->name);
    return 1;
  }
  char found[FORGE_PATH_MAX];
  const char *out;
  if (cmake_detected()) {
    if (cmake_build(cfg, &a->build) != 0 ||
        cmake_find_exe(cfg, &a->build, found, sizeof(found)) != 0)
      return 1;
    out = found;
  } else {
    if (build_project(cfg, &a->build, target) != 0)
      return 1;
    out = build_output_path(cfg, target);
    if (out == NULL)
      out = cfg->output;
  }
  if (fs_kind(out) != FS_FILE) {
    forge_err("forge: '%s' was not produced\n", out);
    return 1;
  }

  char exe[FORGE_PATH_MAX + 3];
  // execvp only skips the PATH search when the name has a slash.
  snprintf(exe, sizeof(exe), "%s%s", strchr(out, '/') ? "" : "./", out);

  int first = a->dashdash + 1;
  int nargs = a->dashdash < forge_argc ? forge_argc - first : 0;
  char **args = malloc((size_t)(nargs + 2) * sizeof(char *));
  if (args == NULL) {
    forge_err("forge: out of memory\n");
    return 1;
  }
  int n = 0;
  args[n++] = exe;
  for (int i = 0; i < nargs; i++)
    args[n++] = forge_argv[first + i];
  args[n] = NULL;

  if (!a->build.quiet)
    fprintf(stderr, "%sRunning %s%s\n", clr(stderr, 'y'), exe, clr(stderr, '0'));
  int rc = proc_run(args);
  free(args);
  return rc < 0 ? 1 : rc;
}

static int cmd_target(const ForgeConfig *cfg, int argc, char *argv[]) {
  if (argc < 3) {
    fprintf(stderr, "Use: forge target list | build NAME | run NAME [-- args]\n");
    return 1;
  }
  const char *sub = argv[2];
  if (strcmp(sub, "list") == 0) {
    if (cfg->ntargets == 0) {
      printf("%s (default target, output %s)\n", cfg->name, cfg->output);
      return 0;
    }
    for (size_t i = 0; i < cfg->ntargets; i++)
      printf("%s  main=%s  output=%s\n", cfg->targets[i].name,
             cfg->targets[i].main, cfg->targets[i].output);
    return 0;
  }
  if (strcmp(sub, "build") == 0 || strcmp(sub, "run") == 0) {
    Args a;
    if (parse_args(argc, argv, 3, &a) != 0)
      return 1;
    if (a.npos < 1) {
      forge_err("forge: target %s needs a target name\n", sub);
      return 1;
    }
    if (strcmp(sub, "build") == 0)
      return build_project(cfg, &a.build, a.positional[0]);
    return run_program(cfg, &a, a.positional[0]);
  }
  forge_err("forge: unknown target command '%s'\n", sub);
  return 1;
}

int main(int argc, char *argv[]) {
  forge_argc = argc;
  forge_argv = argv;

  if (argc < 2) {
    usage(stdout);
    return 0;
  }

  const char *cmd = argv[1];
  if (strcmp(cmd, "--help") == 0 || strcmp(cmd, "-h") == 0 ||
      strcmp(cmd, "help") == 0) {
    usage(stdout);
    return 0;
  }
  if (strcmp(cmd, "--version") == 0 || strcmp(cmd, "-V") == 0) {
    printf("forge %s\n", FORGE_VERSION);
    return 0;
  }

  Args a;
  int rc = 1;

  // Commands that do not need an existing project.
  if (strcmp(cmd, "init") == 0 || strcmp(cmd, "new") == 0) {
    if (parse_args(argc, argv, 2, &a) != 0)
      return 1;
    if (strcmp(cmd, "init") == 0)
      return project_init(a.lib);
    if (a.npos < 1) {
      fprintf(stderr, "Use: forge new [--bin|--lib] <name>\n");
      return 1;
    }
    return project_new(a.positional[0], a.lib);
  }

  static const char *const known[] = {"info",  "build", "run",  "check", "clean",
                                      "test",  "fmt",   "lint", "compare", "target", "add",
                                      "remove", "update", "deps", "tree", "tui", NULL};
  int is_known = 0;
  for (const char *const *k = known; *k; k++)
    if (strcmp(cmd, *k) == 0)
      is_known = 1;
  if (!is_known) {
    forge_err("forge: unknown command '%s'\n\n", cmd);
    usage(stderr);
    return 1;
  }

  if (strcmp(cmd, "target") != 0 && parse_args(argc, argv, 2, &a) != 0)
    return 1;

  ForgeConfig cfg;
  int loaded = config_load(&cfg);
  if (loaded < 0) {
    config_free(&cfg);
    return 1;
  }
  if (loaded > 0) {
    fprintf(stderr, "%sforge: could not open forge.ini, using defaults%s\n", clr(stderr, 'y'), clr(stderr, '0'));
    if (strcmp(cmd, "add") == 0 || strcmp(cmd, "remove") == 0) {
      config_free(&cfg);
      return 1;
    }
  }

  if (strcmp(cmd, "info") == 0)
    rc = project_info(&cfg);
  else if (cmake_detected() && strcmp(cmd, "build") == 0)
    rc = cmake_build(&cfg, &a.build);
  else if (cmake_detected() && (strcmp(cmd, "check") == 0 ||
                                strcmp(cmd, "test") == 0 || strcmp(cmd, "lint") == 0 ||
                                strcmp(cmd, "target") == 0)) {
    forge_err("forge: this is a CMake project; 'forge %s' only supports native "
                    "projects.\n       Use 'forge build', then run ctest from the CMake "
                    "build directory.\n", cmd);
    rc = 1;
  } else if (strcmp(cmd, "build") == 0)
    rc = build_project(&cfg, &a.build, NULL);
  else if (strcmp(cmd, "run") == 0) {
    const char *target = NULL;
    if (cfg.ntargets == 1) {
      target = cfg.targets[0].name;
    } else if (cfg.ntargets > 1) {
      forge_err("forge: several targets defined; use 'forge target run "
                      "<name>' (see 'forge target list')\n");
      rc = 1;
      goto out;
    }
    rc = run_program(&cfg, &a, target);
  } else if (strcmp(cmd, "compare") == 0)
    rc = compare_compilers(&cfg, &a.build);
  else if (strcmp(cmd, "check") == 0)
    rc = build_check(&cfg, &a.build);
  else if (strcmp(cmd, "clean") == 0)
    rc = project_clean(&cfg, a.all);
  else if (strcmp(cmd, "test") == 0)
    rc = build_test(&cfg, &a.build);
  else if (strcmp(cmd, "fmt") == 0)
    rc = tools_fmt(&cfg, a.check);
  else if (strcmp(cmd, "lint") == 0)
    rc = tools_lint(&cfg, &a.build);
  else if (strcmp(cmd, "target") == 0)
    rc = cmd_target(&cfg, argc, argv);
  else if (strcmp(cmd, "add") == 0) {
    if (a.npos < 2) {
      fprintf(stderr, "Use: forge add <name> <path:DIR | git:URL[#ref]>\n");
      rc = 1;
    } else
      rc = deps_add(a.positional[0], a.positional[1]);
  } else if (strcmp(cmd, "remove") == 0) {
    if (a.npos < 1) {
      fprintf(stderr, "Use: forge remove <name>\n");
      rc = 1;
    } else
      rc = deps_remove(a.positional[0]);
  } else if (strcmp(cmd, "update") == 0)
    rc = deps_update(&cfg, &a.build);
  else if (strcmp(cmd, "deps") == 0)
    rc = deps_list(&cfg);
  else if (strcmp(cmd, "tree") == 0)
    rc = deps_tree(&cfg);
  else if (strcmp(cmd, "tui") == 0) {
#ifdef FORGE_TUI
    rc = tui_run(&cfg, argv[0]);
#else
    forge_err("forge: this build has no terminal UI; rebuild with "
                    "-DFORGE_TUI and -lncurses\n");
    rc = 1;
#endif
  }

out:
  deps_cleanup();
  config_free(&cfg);
  return rc;
}
