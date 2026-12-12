#include <stdio.h>
#include <string.h>
#include <stdlib.h>

int main(int argc, char *argv[]) {

    if (argc < 2) {
        printf("Use: forge <command>\n");
    }

    else if (strcmp(argv[1], "init") == 0) {
        printf("initing C project...\n");
        printf("initializing git...");
        system("git init");
        printf("intializing the project...");
        system("mkdir build");
        system("mkdir src");
        system("cd src");
       system("cat > src/main.c << 'EOF'\n"
           "#include <stdio.h>\n"
           "\n"
           "int main() {\n"
           "    printf(\"Hello World!\\n\");\n"
           "    return 0;\n"
           "}\n"
           "EOF");
       }
    else if (strcmp(argv[1], "build") == 0) {
        printf("Building...\n");
    }

    else if (strcmp(argv[1], "run") == 0) {
        printf("Running...\n");
    }

    else if (strcmp(argv[1], "clean") == 0) {
        printf("Cleaning...\n");
    }

    return 0;
}