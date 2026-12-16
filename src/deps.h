#ifndef FORGE_DEPS_H
#define FORGE_DEPS_H

#include "build.h"
#include "config.h"

typedef struct {
  StrList cflags;   // -I flags for dependency headers.
  StrList archives; // Static libraries, dependents before dependencies.
  StrList lib_dirs; // Extra -L directories (without the flag).
  StrList libs;     // Extra libraries (without -l).
} DepInfo;

void depinfo_free(DepInfo *d);

/* Fetch (git), build (as static libraries) and describe every dependency of
 * cfg, transitively. The current directory must be the project root. */
int deps_prepare(const ForgeConfig *cfg, const BuildOpts *opts, DepInfo *out);
void deps_cleanup(void);

int deps_add(const char *name, const char *spec);
int deps_remove(const char *name);
int deps_list(const ForgeConfig *cfg);
int deps_tree(const ForgeConfig *cfg);
/* Re-resolve every git dependency to the newest matching commit and rewrite
 * forge.lock. */
int deps_update(const ForgeConfig *cfg, const BuildOpts *opts);

#endif
