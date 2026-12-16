#ifndef FORGE_BUILD_H
#define FORGE_BUILD_H

#include "config.h"

typedef struct {
  int profile; // PROFILE_DEBUG or PROFILE_RELEASE
  int verbose; // Print every command and up-to-date files.
  int quiet;   // Only print errors and the final summary line.
  int jobs;    // 0 = use forge.ini / number of CPUs.
  int clean_first;
  int force_check_flags; // lint: extra compiler warnings for `check`.
} BuildOpts;

/* Build the project (or one target when only_target != NULL): discover
 * sources, compile what is out of date, prune orphaned objects, link when
 * needed. Returns 0 on success, 1 on failure. */
int build_project(const ForgeConfig *cfg, const BuildOpts *opts,
                  const char *only_target);

/* Syntax-check every source file (no objects, no link). */
int build_check(const ForgeConfig *cfg, const BuildOpts *opts);

/* Compile and run every .c file under tests/ against the project's objects. */
int build_test(const ForgeConfig *cfg, const BuildOpts *opts);

/* Paths of the output for a target (NULL = default output). */
const char *build_output_path(const ForgeConfig *cfg, const char *target);

#endif
