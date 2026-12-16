#ifndef FORGE_PROC_H
#define FORGE_PROC_H

#include <stddef.h>
#include <sys/types.h>

/* Run argv[0] (looked up on PATH) with the given NULL-terminated argument
 * vector, without a shell. stdin/stdout/stderr are inherited.
 * Returns the exit code, 128+N if killed by signal N, 127 if the program
 * could not be executed, or -1 if fork/wait failed. */
int proc_run(char *const argv[]);

/* Start a program without waiting. Returns its pid or -1. */
pid_t proc_spawn(char *const argv[]);
/* Wait for any spawned child; stores its pid. Returns its exit code (same
 * convention as proc_run) or -1 if there is nothing to wait for. */
int proc_wait_any(pid_t *pid_out);

/* Run a program capturing stdout (and stderr too if merge_stderr) into out,
 * NUL-terminated and truncated to outsz-1, with trailing newlines trimmed.
 * Returns the exit code like proc_run. */
int proc_capture(char *const argv[], char *out, size_t outsz, int merge_stderr);

/* Find an executable on PATH. Returns 1 and fills out if found. */
int proc_which(const char *name, char *out, size_t outsz);

#endif
