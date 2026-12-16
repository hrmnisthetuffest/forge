// Optional ncurses front end. Build with: gcc -DFORGE_TUI src/*.c -lncurses
// The normal CLI never depends on this file.

// Keeps the translation unit non-empty (ISO C) when the TUI is compiled out.
typedef int forge_tui_unit;

#ifdef FORGE_TUI

#include "tui.h"

#include "proc.h"

#include <curses.h>
#include <limits.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

typedef struct {
  const char *label;
  const char *args[4]; // forge arguments, NULL-terminated.
} Item;

static const Item ITEMS[] = {
    {"Build (debug)", {"build", "--debug", NULL}},
    {"Build (release)", {"build", "--release", NULL}},
    {"Run", {"run", NULL}},
    {"Test", {"test", NULL}},
    {"Check syntax", {"check", NULL}},
    {"Lint", {"lint", NULL}},
    {"Format check", {"fmt", "--check", NULL}},
    {"Clean", {"clean", NULL}},
    {"Quit", {NULL}},
};
#define NITEMS (sizeof(ITEMS) / sizeof(ITEMS[0]))

enum { C_TITLE = 1, C_SEL, C_OK, C_FAIL, C_DIM };

static void apply_theme(int dark) {
  if (!has_colors())
    return;
  start_color();
  use_default_colors();
  init_pair(C_TITLE, dark ? COLOR_CYAN : COLOR_BLUE, -1);
  init_pair(C_SEL, COLOR_BLACK, dark ? COLOR_CYAN : COLOR_YELLOW);
  init_pair(C_OK, COLOR_GREEN, -1);
  init_pair(C_FAIL, COLOR_RED, -1);
  init_pair(C_DIM, COLOR_WHITE, -1);
}

static void draw(const ForgeConfig *cfg, int sel, const char *status, int status_rc) {
  erase();
  attron(COLOR_PAIR(C_TITLE) | A_BOLD);
  mvprintw(0, 2, "forge  %s %s (%s)", cfg->name, cfg->version,
           cfg->is_lib ? "library" : "binary");
  attroff(COLOR_PAIR(C_TITLE) | A_BOLD);
  mvprintw(1, 2, "source: %s   output: %s", cfg->source, cfg->output);

  for (size_t i = 0; i < NITEMS; i++) {
    if ((int)i == sel)
      attron(COLOR_PAIR(C_SEL));
    mvprintw((int)i + 3, 4, " %-20s ", ITEMS[i].label);
    if ((int)i == sel)
      attroff(COLOR_PAIR(C_SEL));
  }

  int row = (int)NITEMS + 4;
  if (status[0]) {
    attron(COLOR_PAIR(status_rc == 0 ? C_OK : C_FAIL));
    mvprintw(row, 2, "%s", status);
    attroff(COLOR_PAIR(status_rc == 0 ? C_OK : C_FAIL));
  }
  attron(COLOR_PAIR(C_DIM));
  mvprintw(LINES - 1, 2, "up/down or j/k: move   enter: run   t: theme   q: quit");
  attroff(COLOR_PAIR(C_DIM));
  refresh();
}

int tui_run(const ForgeConfig *cfg, const char *self) {
  if (!isatty(STDIN_FILENO) || !isatty(STDOUT_FILENO)) {
    fprintf(stderr, "forge: the terminal UI needs an interactive terminal\n");
    return 1;
  }

  char exe[PATH_MAX];
  ssize_t n = readlink("/proc/self/exe", exe, sizeof(exe) - 1);
  if (n > 0)
    exe[n] = '\0';
  else
    snprintf(exe, sizeof(exe), "%s", self);

  initscr();
  cbreak();
  noecho();
  keypad(stdscr, TRUE);
  curs_set(0);
  int dark = 1;
  apply_theme(dark);

  int sel = 0, status_rc = 0;
  char status[256] = "";
  for (;;) {
    draw(cfg, sel, status, status_rc);
    int ch = getch();
    if (ch == 'q' || ch == 'Q')
      break;
    if ((ch == KEY_UP || ch == 'k') && sel > 0)
      sel--;
    else if ((ch == KEY_DOWN || ch == 'j') && sel < (int)NITEMS - 1)
      sel++;
    else if (ch == 't') {
      dark = !dark;
      apply_theme(dark);
    } else if (ch == '\n' || ch == KEY_ENTER) {
      if (ITEMS[sel].args[0] == NULL)
        break;
      char *av[8];
      int k = 0;
      av[k++] = exe;
      for (int i = 0; ITEMS[sel].args[i]; i++)
        av[k++] = (char *)ITEMS[sel].args[i];
      av[k] = NULL;

      def_prog_mode();
      endwin(); // Hand the terminal to the command so output is readable.
      status_rc = proc_run(av);
      printf("\n[%s exited with %d] press Enter to return...", ITEMS[sel].label,
             status_rc);
      fflush(stdout);
      int c;
      while ((c = getchar()) != '\n' && c != EOF)
        ;
      reset_prog_mode();
      refresh();
      snprintf(status, sizeof(status), "%s: %s", ITEMS[sel].label,
               status_rc == 0 ? "succeeded" : "failed");
    }
  }
  endwin();
  return 0;
}

#endif /* FORGE_TUI */
