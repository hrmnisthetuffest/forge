#ifndef FORGE_TUI_H
#define FORGE_TUI_H

#include "config.h"

/* Interactive terminal menu. Only compiled with -DFORGE_TUI (needs ncurses). */
int tui_run(const ForgeConfig *cfg, const char *self);

#endif
