#ifndef FORGE_COLOR_H
#define FORGE_COLOR_H

#include <stdio.h>

/* ANSI colour for a stream, or "" when it is not a terminal, NO_COLOR is set,
 * or TERM=dumb. FORGE_COLOR=always forces colour on (used by the tests).
 * which: 'r' red (error), 'g' green (success), 'y' yellow (neutral/warning),
 * 't' bold cyan (timings), '0' reset. */
const char *clr(FILE *f, char which);

/* printf-style message to stderr in red. */
void forge_err(const char *fmt, ...) __attribute__((format(printf, 1, 2)));

#endif
