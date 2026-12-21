#ifndef FORGE_CMAKE_H
#define FORGE_CMAKE_H

#include "build.h"
#include "config.h"

/* 1 if the current directory is a CMake project (has CMakeLists.txt). */
int cmake_detected(void);

/* Configure (first time only) and build with CMake in
 * <build_dir>/cmake/<profile>. Returns 0 on success. */
int cmake_build(const ForgeConfig *cfg, const BuildOpts *opts);

/* Find the executable produced by cmake_build. Returns 0 and fills out. */
int cmake_find_exe(const ForgeConfig *cfg, const BuildOpts *opts, char *out, size_t cap);

/* Print "Selected compiler / clang / gcc / cmake / ninja / build system"
 * lines for `forge info`. */
void cmake_print_diagnostics(const ForgeConfig *cfg);

#endif
