#ifndef FORGE_PROJECT_H
#define FORGE_PROJECT_H

#include "config.h"

/* forge new: create ./<name>/ with a starter project. */
int project_new(const char *name, int is_lib);
/* forge init: turn the current directory into a Forge project. */
int project_init(int is_lib);

/* Remove build artifacts. all = also the whole build dir and fetched deps. */
int project_clean(const ForgeConfig *cfg, int all);
/* Remove only the objects of one profile (used by `build --clean`). */
int project_clean_profile(const ForgeConfig *cfg, int profile);

int project_info(const ForgeConfig *cfg);

/* Remove a directory only if it passes the same safety checks as `forge clean`
 * (inside the project, not a source dir, ...). Returns 0 or -1. */
int project_remove_dir_checked(const ForgeConfig *cfg, const char *path);

#endif
