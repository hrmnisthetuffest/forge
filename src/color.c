#define _XOPEN_SOURCE 700
#include "color.h"

#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

const char *clr(FILE *f, char which) {
  const char *force = getenv("FORGE_COLOR");
  int on;
  if (force && strcmp(force, "always") == 0)
    on = 1;
  else {
    const char *term = getenv("TERM");
    on = isatty(fileno(f)) && !getenv("NO_COLOR") && !(term && strcmp(term, "dumb") == 0);
  }
  if (!on)
    return "";
  switch (which) {
  case 'r': return "\033[31m";
  case 'g': return "\033[32m";
  case 'y': return "\033[33m";
  case 't': return "\033[1;36m";
  default:  return "\033[0m";
  }
}

void forge_err(const char *fmt, ...) {
  va_list ap;
  fputs(clr(stderr, 'r'), stderr);
  va_start(ap, fmt);
  vfprintf(stderr, fmt, ap);
  va_end(ap);
  // Reset before the trailing newline so the colour never bleeds onward.
  fputs(clr(stderr, '0'), stderr);
}
