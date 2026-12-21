#ifndef FORGE_CONFIG_H
#define FORGE_CONFIG_H

#include "fs.h"

#define FORGE_PATH_MAX 512
#define FORGE_NAME_MAX 64

typedef enum { PROFILE_DEBUG = 0, PROFILE_RELEASE = 1 } Profile;
extern const char *const PROFILE_NAMES[2];

typedef struct {
  StrList cflags, ldflags, defines;
  int has_cflags; // An explicit cflags key replaces the built-in default.
} ProfileCfg;

typedef struct {
  char name[FORGE_NAME_MAX];
  char main[FORGE_PATH_MAX];   // Entry .c file of this executable.
  char output[FORGE_PATH_MAX]; // Empty = <build_dir>/<name>.
} Target;

typedef struct {
  char name[FORGE_NAME_MAX];
  int is_git;
  char loc[FORGE_PATH_MAX]; // Local path or git URL.
  char ref[128];            // Git tag/branch/commit (optional).
} Dep;

typedef struct {
  // [project]
  char name[FORGE_NAME_MAX];
  char version[32];
  int is_lib; // type = lib

  // [build]
  char compiler[128];
  int compiler_set; // chosen in forge.ini (as opposed to the clang default)
  char source[FORGE_PATH_MAX]; // A directory (scanned recursively) or a .c file.
  char output[FORGE_PATH_MAX]; // The executable (or static library).
  int output_set;
  char build_dir[FORGE_PATH_MAX];
  char main_file[FORGE_PATH_MAX]; // Entry point shared by tests; "" = default.
  int jobs;                       // 0 = number of CPUs.
  StrList cflags, ldflags, include_dirs, lib_dirs, libs, defines;

  ProfileCfg profile[2]; // [profile.debug] / [profile.release]

  Target *targets; // [target.NAME]
  size_t ntargets;
  Dep *deps; // [dependencies]
  size_t ndeps;
} ForgeConfig;

/* Fill cfg with defaults, then override from ./forge.ini.
 * Returns 0 on success, 1 if forge.ini does not exist (defaults are kept),
 * -1 on an invalid file (a message has been printed). */
int config_load(ForgeConfig *cfg);
void config_free(ForgeConfig *cfg);

/* Split a value into tokens, honouring quotes and backslashes. */
int config_tokenize(const char *value, StrList *out);

/* Validate a project/target/dependency name. */
int config_valid_name(const char *name);

#endif
