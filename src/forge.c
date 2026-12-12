#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

int main(int argc, char *argv[]) {

  char build_source[100] = "src/main.c"; // Default source file.
  char build_output[100] = "build/main"; // Default output file.

  // This function reads forge.ini.
  void read_config() {

    FILE *file = fopen("forge.ini", "r"); // Open the configuration file.

    if (file == NULL) { // Check if the file failed to open.
      printf("Could not open forge.ini!\n"); // Show an error.
      return;                                // Stop reading.
    }

    char line[256]; // Temporary storage for each line.

    while (fgets(line, sizeof(line), file)) { // Read one line at a time.

      char *equals = strchr(line, '='); // Find the equals sign.

      if (equals == NULL)
        continue; // Ignore lines without an equals sign.

      *equals = '\0'; // Split the line into key and value.

      char *key = line;         // Everything before '=' is the key.
      char *value = equals + 1; // Everything after '=' is the value.

      value[strcspn(value, "\r\n")] = '\0'; // Remove the newline.

      if (strcmp(key, "source ") == 0 || strcmp(key, "source") == 0) {
        sscanf(value, "%99s", build_source); // Store the source path.
      }

      if (strcmp(key, "output ") == 0 || strcmp(key, "output") == 0) {
        sscanf(value, "%99s", build_output); // Store the output path.
      }
    }

    fclose(file); // Close the configuration file.
  }

  if (argc < 2) {
    printf("Use: forge <command>\n");
    return 0;
  }

  read_config(); // Load forge.ini once for every command.

  if (strcmp(argv[1], "init") == 0) {
    printf("initing C project...\n");
    printf("initializing git...\n");
    system("git init");
    printf("intializing the project...\n");
    system("mkdir -p build src");
    system("cat > src/main.c << 'EOF'\n"
           "#include <stdio.h>\n"
           "\n"
           "int main() {\n"
           "    printf(\"Hello World!\\n\");\n"
           "    return 0;\n"
           "}\n"
           "EOF");
    system("cat > forge.ini << 'EOF'\n"
           "[project]\n"
           "name = my-project\n"
           "version = 0.1.0\n"
           "language = c\n"
           "\n"
           "[build]\n"
           "compiler = gcc\n"
           "source = src/main.c\n"
           "output = build/main\n"
           "EOF");
  } else if (strcmp(argv[1], "init") == 0) {
    printf("initing C project...\n");
    printf("initializing git...\n");
    system("git init");
    printf("intializing the project...\n");
    system("mkdir build");
    system("mkdir src");
    system("cat > src/main.c << 'EOF'\n"
           "#include <stdio.h>\n"
           "\n"
           "int main() {\n"
           "    printf(\"Hello World!\\n\");\n"
           "    return 0;\n"
           "}\n"
           "EOF");
    system("cat > forge.ini << 'EOF'\n"
           "[project]\n"
           "name = my-project\n"
           "version = 0.1.0\n"
           "language = c\n"
           "\n"
           "[build]\n"
           "compiler = gcc\n"
           "source = src/main.c\n"
           "output = build/main\n"
           "EOF");
  } else if (strcmp(argv[1], "build") == 0) {
    printf("Building...\n");

    // Reject paths that gcc would read as an option.
    if (build_source[0] == '-' || build_output[0] == '-') {
      printf("Invalid path in forge.ini\n");
      return 1;
    }

    // Store start and end times
    struct timespec start, end;

    // Start timer
    clock_gettime(CLOCK_MONOTONIC, &start);

    // Execute GCC directly (no shell) and compile the project
    int result = 1;
    pid_t pid = fork();
    if (pid == 0) {
      execlp("gcc", "gcc", build_source, "-o", build_output, (char *)NULL);
      _exit(127); // Only reached if exec fails.
    } else if (pid > 0) {
      int status = 0;
      if (waitpid(pid, &status, 0) > 0 && WIFEXITED(status)) {
        result = WEXITSTATUS(status);
      }
    }

    // Stop timer
    clock_gettime(CLOCK_MONOTONIC, &end);

    // Calculate compilation time
    double elapsed = (end.tv_sec - start.tv_sec) +
                     (end.tv_nsec - start.tv_nsec) / 1000000000.0;

    // Display result
    if (result == 0) {
      printf("\nBuild successful!\n");
      printf("Finished in %.3f seconds\n", elapsed);
    } else {
      printf("\nBuild failed!\n");
      return 1; // Non-zero exit so scripts can detect failure.
    }
  }

  else if (strcmp(argv[1], "run") == 0) {
    printf("Running...\n");

    // Reject paths that could be read as an option.
    if (build_output[0] == '-') {
      printf("Invalid output path in forge.ini\n");
      return 1;
    }

    // Execute the binary directly (no shell).
    pid_t pid = fork();
    if (pid == 0) {
      execl(build_output, build_output, (char *)NULL);
      _exit(127); // Only reached if exec fails.
    } else if (pid > 0) {
      int status = 0;
      waitpid(pid, &status, 0);
    }

  }

  else if (strcmp(argv[1], "check") == 0) {
    printf("Checking project...\n");

    // Reject source paths that gcc would read as an option.
    if (build_source[0] == '-') {
      printf("Invalid source path: %s\n", build_source);
      return 1;
    }

    struct timespec start, end;

    // Start timer
    clock_gettime(CLOCK_MONOTONIC, &start);

    // Execute check without a shell, passing arguments directly to gcc.
    int result = 1;
    pid_t pid = fork();
    if (pid == 0) {
      execlp("gcc", "gcc", "-fsyntax-only", build_source, (char *)NULL);
      _exit(127); // Only reached if exec fails.
    } else if (pid > 0) {
      int status = 0;
      if (waitpid(pid, &status, 0) > 0 && WIFEXITED(status)) {
        result = WEXITSTATUS(status);
      }
    }

    // Stop timer
    clock_gettime(CLOCK_MONOTONIC, &end);

    // Calculate elapsed time
    double elapsed = (end.tv_sec - start.tv_sec) +
                     (end.tv_nsec - start.tv_nsec) / 1000000000.0;

    // Display result
    if (result == 0) {
      printf("\nCheck successful!\n");
      printf("Finished in %.3f seconds\n", elapsed);
    } else {
      printf("\nCheck failed!\n");
      printf("Finished in %.3f seconds\n", elapsed);
      return 1; // Non-zero exit so scripts can detect failure.
    }
  }

  return 0;
}
