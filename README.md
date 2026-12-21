# ⚒️ forge

**A small, cargo-inspired build system and project manager for C.**
Written in C, no dependencies beyond `gcc` (or `clang`) and a POSIX system.

```
forge new hello      →  scaffold a project
forge build          →  discover, compile what changed, link
forge run -- a b     →  build if needed, then run with arguments
forge test           →  build and run tests/*.c
```

## Quick start

```sh
# 1. Build forge itself
gcc -Wall -Wextra -o src/forge src/*.c

# 2. Put it on your PATH
mkdir -p ~/.local/bin
ln -sfn "$(pwd)/src/forge" ~/.local/bin/forge

# 3. Create and run a project
forge new hello && cd hello
forge run
```

Optional terminal UI (needs ncurses; the normal CLI never does):
`gcc -DFORGE_TUI -o src/forge src/*.c -lncurses`, then `forge tui`.

## How building works

`forge build` never needs a source list. It scans `source` recursively, compiles
each `.c` file **separately** into `build/<profile>/obj/<path>.o` (so
`src/a/util.c` and `src/b/util.c` never collide), and links the objects.

It is incremental. A file is recompiled only when

- the `.c` file or any header recorded in its `-MMD` dependency file changed
  (or a header was deleted),
- the compile command changed (flags, defines, include dirs, profile),
- the compiler binary changed (path or modification time),
- its object or stamp is missing (this also covers interrupted builds).

The executable is relinked when an object, a dependency archive, or the link
command changed, or the output is missing. Objects of deleted sources are
removed. Profiles use separate object directories, so `--debug` and `--release`
never reuse each other's objects.

Compilation runs in parallel (`-j N`, `jobs = N`, default: number of CPUs).
Compile errors stop the build; nothing is linked after a failure. All forge
status goes to **stderr**, so `forge run > out.txt` contains only the program's
output.

## Commands

| Command | What it does |
| --- | --- |
| `forge new [--bin\|--lib] NAME` | Create `NAME/` with `forge.ini`, `src/`, `include/`, `tests/`, `build/`, `.gitignore`, git repo |
| `forge init [--lib]` | Same, in the current directory; never overwrites files |
| `forge build [--debug\|--release] [-v\|-q] [--clean] [-j N]` | Incremental build (default profile: debug) |
| `forge run [--debug\|--release] [-- args]` | Build, run, return the program's exit code |
| `forge check` | `-fsyntax-only` on every source file |
| `forge test [--verbose]` | Build `tests/**/*.c`, each linked with the project's non-`main` objects; exit 0 = pass |
| `forge clean [--all]` | Remove build artifacts (`--all`: whole build dir and fetched deps) |
| `forge target list \| build NAME \| run NAME [-- args]` | Multiple executables sharing code |
| `forge fmt [--check]` | `clang-format` over sources and headers |
| `forge lint` | Strict warnings, then `clang-tidy` / `cppcheck` if installed |
| `forge add NAME SPEC`, `remove NAME`, `update`, `deps`, `tree` | Dependencies |
| `forge info`, `--help`, `--version`, `tui` | |

Exit codes: `0` success, `1` failure; `run` returns the program's own code.

## Compiler and CMake

- **Compiler:** `[compiler] type = clang|gcc`. Clang is the default when nothing is
  set. The selected compiler must be installed; Forge never silently switches to the
  other one and prints how to fix it. The older `[build] compiler = <command>` still
  works (any compiler command). `forge info` shows the selected compiler, the
  detected clang/gcc/cmake/ninja versions and the detected build system.
- **CMake:** if the project directory has a `CMakeLists.txt`, `forge build` uses
  CMake instead of the native workflow (no INI switch needed, `.c` files next to it
  don't matter). Forge configures once into `<build_dir>/cmake/<profile>`
  (`-DCMAKE_C_COMPILER=<selected>`, `CXX` set to the matching `clang++`/`g++`,
  `CMAKE_BUILD_TYPE=Debug|Release`), preferring the Ninja generator, then Unix
  Makefiles, then CMake's default, and then runs `cmake --build`
  (`-j N` and `--verbose` are passed on). Requires CMake 3.13+.
- **`forge compare [--release]`** builds the project from scratch with every installed
  compiler (clang, gcc) in a scratch directory (`<build_dir>/compare`, removed
  afterwards), then compares build time (differences under 5% count as equal),
  binary size (native only) and warning count, and recommends one. It is a single
  clean build per compiler and does not measure the program's run-time speed.
- CMake caches the compiler. If `forge.ini` selects a different compiler than an
  existing build directory was configured with, Forge stops and tells you to run
  `forge clean` (which removes `<build_dir>/cmake`).
- For CMake projects Forge handles `build`, `run` and `clean`. `run` builds, then runs
  the executable found at the top of `<build_dir>/cmake/<profile>/` (the one named
  after the project if there are several; arguments after `--` are passed on).
  `check`, `test`, `lint` and `target` report that they need a native project; use
  `ctest` in the build directory.

## forge.ini

```ini
[project]
name = hello
version = 0.1.0
type = bin                 ; bin (default) or lib (static library via ar)

[compiler]
type = clang               ; clang (default) or gcc

[build]
source = src               ; a directory (recursive) or a single .c file
output = build/hello
build_dir = build          ; objects live in build/<profile>/obj
cflags = -std=c11
ldflags =
include_dirs = vendor/include   ; `include/` is added automatically
lib_dirs = /opt/lib
libs = m pthread
defines = VERSION='"1.0"'  ; quotes keep spaces together
jobs = 0                   ; 0 = number of CPUs
main = src/main.c          ; entry point excluded from test links (default <source>/main.c)

[profile.debug]
cflags = -g -O0
[profile.release]
cflags = -O2 -DNDEBUG
defines = NDEBUG_EXTRA

[target.editor]            ; optional: several executables from one tree
main = src/editor.c
output = build/editor
[target.server]
main = src/server.c

[dependencies]
mathlib = path:../mathlib
json    = git:https://example.com/json.git#v1.2.0
```

Only `source` and `output` are required knowledge; everything else is optional.
Files without section headers (the original format) still work. Profile
`cflags` replace the built-in defaults (`-g -O0` / `-O2 -DNDEBUG`); `-Wall
-Wextra` are always on.

With `[target.*]` sections, every `.c` file that is not a target's `main` is
shared by all targets.

## Dependencies

A dependency is another Forge project with `type = lib`. Forge builds it into a
static library, adds its `include/` directory (or source dir) to your include
path and links it, including transitive dependencies (in link order, with cycle
detection).

- `path:DIR` — a local project.
- `git:URL[#ref]` — cloned into `.forge/deps/NAME`; `ref` is a tag, branch or
  commit. The exact commit is pinned in `forge.lock` (`name sha url ref`);
  later builds check out that commit and verify `HEAD` matches it, so a
  tampered or moved checkout is rejected. `forge update` re-resolves refs and
  rewrites the lock.

## Layout of forge's own source

```
src/forge.c    CLI parsing and dispatch
src/config.c   forge.ini parser (sections, quoted lists)
src/build.c    discovery, incremental compile, link, check, test
src/deps.c     dependencies, forge.lock, add/remove/tree
src/project.c  new/init, clean (with safety checks), info
src/tools.c    fmt / lint
src/fs.c       directory scan, mkdir -p, atomic write, safe tree removal
src/proc.c     fork/execvp wrappers (no shell anywhere)
src/tui.c      optional ncurses menu (-DFORGE_TUI)
tests/run.sh   regression tests: tests/run.sh path/to/forge
```

Platform-specific code is confined to `fs.c` and `proc.c`.

## Limitations

- Linux is tested. macOS should work (POSIX APIs; CI builds it) but I have not
  run it. Windows is not supported (use WSL/MSYS2).
- Only GCC-style compilers (`gcc`, `clang`) — `-MMD -MF` is required. MSVC is
  not supported.
- Dependency versions are tags/branches/commits, not semver ranges. Path
  dependencies are not integrity-checked.
- System headers are not tracked (`-MMD`); a changed compiler binary is.
- The TUI is a menu launcher, not a live build dashboard.
- `forge test` treats each `tests/*.c` file as one program (exit code 0 = pass);
  there is no test framework.

---

<p align="center"><sub>Built with C and a little bit of fire.</sub></p>
