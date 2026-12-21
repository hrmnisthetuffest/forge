#include "proc.h"
#include "color.h"

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

static int decode_status(int status) {
  if (WIFEXITED(status))
    return WEXITSTATUS(status);
  if (WIFSIGNALED(status))
    return 128 + WTERMSIG(status);
  return -1;
}

static int wait_for(pid_t pid, pid_t *got) {
  int status = 0;
  pid_t r;
  while ((r = waitpid(pid, &status, 0)) < 0) {
    if (errno != EINTR) {
      if (errno != ECHILD)
        forge_err("forge: waitpid failed: %s\n", strerror(errno));
      return -1;
    }
  }
  if (got)
    *got = r;
  return decode_status(status);
}

static void exec_or_die(char *const argv[]) {
  execvp(argv[0], argv);
  forge_err("forge: cannot execute '%s': %s\n", argv[0], strerror(errno));
  _exit(127);
}

pid_t proc_spawn(char *const argv[]) {
  fflush(stdout); // Don't let buffered output be duplicated into the child.
  fflush(stderr);
  pid_t pid = fork();
  if (pid < 0) {
    forge_err("forge: fork failed: %s\n", strerror(errno));
    return -1;
  }
  if (pid == 0)
    exec_or_die(argv);
  return pid;
}

int proc_run(char *const argv[]) {
  pid_t pid = proc_spawn(argv);
  if (pid < 0)
    return -1;
  return wait_for(pid, NULL);
}

int proc_wait_any(pid_t *pid_out) { return wait_for(-1, pid_out); }

int proc_capture(char *const argv[], char *out, size_t outsz,
                 int merge_stderr) {
  int fds[2];
  if (pipe(fds) != 0)
    return -1;
  fflush(stdout);
  fflush(stderr);
  pid_t pid = fork();
  if (pid < 0) {
    close(fds[0]);
    close(fds[1]);
    return -1;
  }
  if (pid == 0) {
    close(fds[0]);
    dup2(fds[1], STDOUT_FILENO);
    if (merge_stderr)
      dup2(fds[1], STDERR_FILENO);
    close(fds[1]);
    exec_or_die(argv);
  }
  close(fds[1]);

  size_t len = 0;
  char chunk[4096];
  ssize_t n;
  while ((n = read(fds[0], chunk, sizeof(chunk))) != 0) {
    if (n < 0) {
      if (errno == EINTR)
        continue;
      break;
    }
    size_t room = outsz > len + 1 ? outsz - len - 1 : 0;
    size_t take = (size_t)n < room ? (size_t)n : room;
    memcpy(out + len, chunk, take); // Excess is read and discarded.
    len += take;
  }
  close(fds[0]);
  out[len] = '\0';
  while (len > 0 && (out[len - 1] == '\n' || out[len - 1] == '\r'))
    out[--len] = '\0';
  return wait_for(pid, NULL);
}

int proc_which(const char *name, char *out, size_t outsz) {
  if (strchr(name, '/')) {
    if (access(name, X_OK) == 0 && strlen(name) < outsz) {
      strcpy(out, name);
      return 1;
    }
    return 0;
  }
  const char *path = getenv("PATH");
  if (path == NULL)
    return 0;
  char *copy = strdup(path);
  if (copy == NULL)
    return 0;
  int found = 0;
  char *save = NULL;
  for (char *dir = strtok_r(copy, ":", &save); dir && !found;
       dir = strtok_r(NULL, ":", &save)) {
    char cand[PATH_MAX];
    if (snprintf(cand, sizeof(cand), "%s/%s", *dir ? dir : ".", name) >=
        (int)sizeof(cand))
      continue;
    struct stat st;
    if (stat(cand, &st) == 0 && S_ISREG(st.st_mode) && access(cand, X_OK) == 0 &&
        strlen(cand) < outsz) {
      strcpy(out, cand);
      found = 1;
    }
  }
  free(copy);
  return found;
}
