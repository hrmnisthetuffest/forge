#ifndef FORGE_TOOLS_H
#define FORGE_TOOLS_H

#include "build.h"
#include "config.h"

/* forge fmt [--check]: run clang-format over sources and headers. */
int tools_fmt(const ForgeConfig *cfg, int check_only);

/* forge lint: strict compiler warnings, then clang-tidy / cppcheck when
 * installed. */
int tools_lint(const ForgeConfig *cfg, const BuildOpts *opts);

#endif
