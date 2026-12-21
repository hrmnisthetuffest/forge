#ifndef FORGE_COMPARE_H
#define FORGE_COMPARE_H

#include "build.h"
#include "config.h"

/* Build the project from scratch with every installed compiler (clang, gcc)
 * in a scratch directory under build_dir, compare build time, binary size and
 * warning count, and recommend one. Returns 0 on success. */
int compare_compilers(const ForgeConfig *cfg, const BuildOpts *opts);

#endif
