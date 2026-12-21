#include "config.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

const char *const PROFILE_NAMES[2] = {"debug", "release"};

typedef enum {
  SEC_NONE,
  SEC_PROJECT,
  SEC_BUILD,
  SEC_PROFILE,
  SEC_TARGET,
  SEC_DEPS,
  SEC_COMPILER,
  SEC_OTHER
} Section;

static char *trim(char *s) {
  while (isspace((unsigned char)*s))
    s++;
  size_t n = strlen(s);
  while (n > 0 && isspace((unsigned char)s[n - 1]))
    s[--n] = '\0';
  return s;
}

int config_valid_name(const char *name) {
  size_t n = strlen(name);
  if (n == 0 || n >= FORGE_NAME_MAX)
    return 0;
  if (!isalpha((unsigned char)name[0]) && name[0] != '_')
    return 0;
  for (size_t i = 1; i < n; i++) {
    unsigned char c = (unsigned char)name[i];
    if (!isalnum(c) && c != '_' && c != '-')
      return 0;
  }
  return 1;
}

int config_tokenize(const char *value, StrList *out) {
  size_t n = strlen(value);
  char *tok = malloc(n + 1);
  if (tok == NULL)
    return -1;

  const char *p = value;
  int rc = 0;
  while (*p && rc == 0) {
    while (isspace((unsigned char)*p))
      p++;
    if (!*p)
      break;
    size_t len = 0;
    char quote = 0;
    while (*p && (quote || !isspace((unsigned char)*p))) {
      if (quote) {
        if (*p == quote)
          quote = 0;
        else if (*p == '\\' && quote == '"' && p[1])
          tok[len++] = *++p;
        else
          tok[len++] = *p;
      } else if (*p == '"' || *p == '\'') {
        quote = *p;
      } else if (*p == '\\' && p[1]) {
        tok[len++] = *++p;
      } else {
        tok[len++] = *p;
      }
      p++;
    }
    if (quote) {
      fprintf(stderr, "forge: unterminated quote in forge.ini value: %s\n",
              value);
      rc = -1;
      break;
    }
    tok[len] = '\0';
    if (strlist_push(out, tok) != 0)
      rc = -1;
  }
  free(tok);
  return rc;
}

static int store(char *dst, size_t cap, const char *key, const char *value) {
  if (strlen(value) >= cap) {
    fprintf(stderr, "forge: value of '%s' in forge.ini is too long\n", key);
    return -1;
  }
  strcpy(dst, value);
  return 0;
}

static Target *find_target(ForgeConfig *cfg, const char *name) {
  for (size_t i = 0; i < cfg->ntargets; i++)
    if (strcmp(cfg->targets[i].name, name) == 0)
      return &cfg->targets[i];
  return NULL;
}

static Target *add_target(ForgeConfig *cfg, const char *name) {
  Target *t = find_target(cfg, name);
  if (t)
    return t;
  Target *grown = realloc(cfg->targets, (cfg->ntargets + 1) * sizeof(Target));
  if (grown == NULL)
    return NULL;
  cfg->targets = grown;
  t = &cfg->targets[cfg->ntargets++];
  memset(t, 0, sizeof(*t));
  snprintf(t->name, sizeof(t->name), "%s", name);
  return t;
}

static int parse_dep(ForgeConfig *cfg, const char *name, const char *value) {
  if (!config_valid_name(name)) {
    fprintf(stderr, "forge: invalid dependency name '%s'\n", name);
    return -1;
  }
  Dep d;
  memset(&d, 0, sizeof(d));
  snprintf(d.name, sizeof(d.name), "%s", name);

  const char *spec;
  if (strncmp(value, "path:", 5) == 0) {
    spec = value + 5;
  } else if (strncmp(value, "git:", 4) == 0) {
    d.is_git = 1;
    spec = value + 4;
  } else {
    fprintf(stderr,
            "forge: dependency '%s' must be 'path:<dir>' or 'git:<url>[#ref]'\n",
            name);
    return -1;
  }
  const char *hash = d.is_git ? strrchr(spec, '#') : NULL;
  size_t loclen = hash ? (size_t)(hash - spec) : strlen(spec);
  if (loclen == 0 || loclen >= sizeof(d.loc) ||
      (hash && strlen(hash + 1) >= sizeof(d.ref))) {
    fprintf(stderr, "forge: bad location for dependency '%s'\n", name);
    return -1;
  }
  memcpy(d.loc, spec, loclen);
  d.loc[loclen] = '\0';
  if (hash)
    strcpy(d.ref, hash + 1);
  if (d.loc[0] == '-' || d.ref[0] == '-') {
    fprintf(stderr, "forge: bad location for dependency '%s'\n", name);
    return -1;
  }

  Dep *grown = realloc(cfg->deps, (cfg->ndeps + 1) * sizeof(Dep));
  if (grown == NULL)
    return -1;
  cfg->deps = grown;
  cfg->deps[cfg->ndeps++] = d;
  return 0;
}

static int set_list(StrList *list, const char *value) {
  strlist_free(list); // A later assignment replaces an earlier one.
  return config_tokenize(value, list);
}

static void set_defaults(ForgeConfig *cfg) {
  memset(cfg, 0, sizeof(*cfg));
  strcpy(cfg->name, "project");
  strcpy(cfg->version, "0.1.0");
  strcpy(cfg->compiler, "clang"); // default; see [compiler] type
  strcpy(cfg->source, "src");
  strcpy(cfg->output, "build/main");
  strcpy(cfg->build_dir, "build");
}

void config_free(ForgeConfig *cfg) {
  strlist_free(&cfg->cflags);
  strlist_free(&cfg->ldflags);
  strlist_free(&cfg->include_dirs);
  strlist_free(&cfg->lib_dirs);
  strlist_free(&cfg->libs);
  strlist_free(&cfg->defines);
  for (int i = 0; i < 2; i++) {
    strlist_free(&cfg->profile[i].cflags);
    strlist_free(&cfg->profile[i].ldflags);
    strlist_free(&cfg->profile[i].defines);
  }
  free(cfg->targets);
  free(cfg->deps);
  memset(cfg, 0, sizeof(*cfg));
}

static int apply(ForgeConfig *cfg, Section sec, int prof, Target *target,
                 const char *key, const char *value) {
  switch (sec) {
  case SEC_PROJECT:
    if (strcmp(key, "name") == 0)
      return store(cfg->name, sizeof(cfg->name), key, value);
    if (strcmp(key, "version") == 0)
      return store(cfg->version, sizeof(cfg->version), key, value);
    if (strcmp(key, "type") == 0) {
      if (strcmp(value, "lib") == 0)
        cfg->is_lib = 1;
      else if (strcmp(value, "bin") == 0)
        cfg->is_lib = 0;
      else {
        fprintf(stderr, "forge: type must be 'bin' or 'lib', got '%s'\n", value);
        return -1;
      }
    }
    return 0;

  case SEC_NONE: // The original format had no required section.
  case SEC_BUILD:
    if (strcmp(key, "source") == 0)
      return store(cfg->source, sizeof(cfg->source), key, value);
    if (strcmp(key, "output") == 0) {
      cfg->output_set = 1;
      return store(cfg->output, sizeof(cfg->output), key, value);
    }
    if (strcmp(key, "compiler") == 0) { // legacy spelling, any compiler command
      cfg->compiler_set = 1;
      return store(cfg->compiler, sizeof(cfg->compiler), key, value);
    }
    if (strcmp(key, "build_dir") == 0)
      return store(cfg->build_dir, sizeof(cfg->build_dir), key, value);
    if (strcmp(key, "main") == 0)
      return store(cfg->main_file, sizeof(cfg->main_file), key, value);
    if (strcmp(key, "jobs") == 0) {
      char *end;
      long j = strtol(value, &end, 10);
      if (*value == '\0' || *end != '\0' || j < 0 || j > 256) {
        fprintf(stderr, "forge: jobs must be a number from 0 to 256\n");
        return -1;
      }
      cfg->jobs = (int)j;
      return 0;
    }
    if (strcmp(key, "cflags") == 0)
      return set_list(&cfg->cflags, value);
    if (strcmp(key, "ldflags") == 0)
      return set_list(&cfg->ldflags, value);
    if (strcmp(key, "include_dirs") == 0)
      return set_list(&cfg->include_dirs, value);
    if (strcmp(key, "lib_dirs") == 0)
      return set_list(&cfg->lib_dirs, value);
    if (strcmp(key, "libs") == 0)
      return set_list(&cfg->libs, value);
    if (strcmp(key, "defines") == 0)
      return set_list(&cfg->defines, value);
    return 0;

  case SEC_PROFILE: {
    ProfileCfg *p = &cfg->profile[prof];
    if (strcmp(key, "cflags") == 0) {
      p->has_cflags = 1;
      return set_list(&p->cflags, value);
    }
    if (strcmp(key, "ldflags") == 0)
      return set_list(&p->ldflags, value);
    if (strcmp(key, "defines") == 0)
      return set_list(&p->defines, value);
    return 0;
  }

  case SEC_TARGET:
    if (strcmp(key, "main") == 0)
      return store(target->main, sizeof(target->main), key, value);
    if (strcmp(key, "output") == 0)
      return store(target->output, sizeof(target->output), key, value);
    return 0;

  case SEC_DEPS:
    return parse_dep(cfg, key, value);

  case SEC_COMPILER:
    if (strcmp(key, "type") == 0) {
      if (strcmp(value, "clang") != 0 && strcmp(value, "gcc") != 0) {
        fprintf(stderr, "forge: [compiler] type must be 'clang' or 'gcc', got '%s'\n",
                value);
        return -1;
      }
      cfg->compiler_set = 1;
      return store(cfg->compiler, sizeof(cfg->compiler), key, value);
    }
    return 0;

  case SEC_OTHER:
    return 0;
  }
  return 0;
}

int config_load(ForgeConfig *cfg) {
  set_defaults(cfg);

  FILE *file = fopen("forge.ini", "r");
  if (file == NULL)
    return 1;

  int rc = 0;
  Section sec = SEC_NONE;
  int prof = 0;
  Target *target = NULL;
  char line[2048];

  while (fgets(line, sizeof(line), file)) {
    // A line longer than the buffer is an error, not a silent truncation.
    if (!strchr(line, '\n') && !feof(file)) {
      fprintf(stderr, "forge: line too long in forge.ini\n");
      rc = -1;
      break;
    }

    char *text = trim(line);
    if (*text == '\0' || *text == '#' || *text == ';')
      continue;

    if (*text == '[') {
      char *close = strchr(text, ']');
      if (close == NULL) {
        fprintf(stderr, "forge: malformed section header: %s\n", text);
        rc = -1;
        break;
      }
      *close = '\0';
      const char *name = trim(text + 1);
      if (strcmp(name, "project") == 0)
        sec = SEC_PROJECT;
      else if (strcmp(name, "build") == 0)
        sec = SEC_BUILD;
      else if (strcmp(name, "compiler") == 0)
        sec = SEC_COMPILER;
      else if (strcmp(name, "dependencies") == 0)
        sec = SEC_DEPS;
      else if (strncmp(name, "profile.", 8) == 0) {
        sec = SEC_OTHER;
        for (int i = 0; i < 2; i++) {
          if (strcmp(name + 8, PROFILE_NAMES[i]) == 0) {
            sec = SEC_PROFILE;
            prof = i;
          }
        }
      } else if (strncmp(name, "target.", 7) == 0) {
        if (!config_valid_name(name + 7)) {
          fprintf(stderr, "forge: invalid target name '%s'\n", name + 7);
          rc = -1;
          break;
        }
        sec = SEC_TARGET;
        target = add_target(cfg, name + 7);
        if (target == NULL) {
          rc = -1;
          break;
        }
      } else
        sec = SEC_OTHER;
      continue;
    }

    char *equals = strchr(text, '=');
    if (equals == NULL)
      continue;
    *equals = '\0';
    char *key = trim(text);
    char *value = trim(equals + 1);

    if (apply(cfg, sec, prof, target, key, value) != 0)
      rc = -1;
  }

  fclose(file);
  if (rc != 0)
    return rc;

  if (cfg->is_lib && !cfg->output_set &&
      snprintf(cfg->output, sizeof(cfg->output), "%s/lib%s.a", cfg->build_dir,
               cfg->name) >= (int)sizeof(cfg->output)) {
    fprintf(stderr, "forge: build_dir is too long\n");
    return -1;
  }
  for (size_t i = 0; i < cfg->ntargets; i++) {
    if (cfg->targets[i].main[0] == '\0') {
      fprintf(stderr, "forge: target '%s' has no 'main' file\n",
              cfg->targets[i].name);
      return -1;
    }
    if (cfg->targets[i].output[0] == '\0' &&
        snprintf(cfg->targets[i].output, sizeof(cfg->targets[i].output),
                 "%s/%s", cfg->build_dir,
                 cfg->targets[i].name) >= (int)sizeof(cfg->targets[i].output)) {
      fprintf(stderr, "forge: build_dir is too long\n");
      return -1;
    }
  }
  return 0;
}
