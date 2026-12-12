# ⚒️ forge

**A tiny, cargo-inspired build tool for C.**
Scaffold, build, run, and syntax-check a C project with one command.

```
forge init    →  scaffold a project
forge build   →  compile
forge run     →  compile-free launch of the last build
forge check   →  fast syntax-only check
```

---

## ✨ Features

- **Zero dependencies** — a single C file, built with `gcc`.
- **Config via `forge.ini`** — choose your source file and output binary.
- **Timed builds** — every `build` and `check` reports how long it took.
- **Scriptable** — `check` and `build` return a non-zero exit code on failure.

## 🚀 Quick start

```sh
# 1. Build forge itself
gcc -Wall -Wextra -o src/forge src/forge.c

# 2. Create a new C project
./src/forge init

# 3. Build, run, and check it
./src/forge build
./src/forge run
./src/forge check
```

### Add forge to your PATH

Link the binary into a folder on your `PATH` so `forge` works from any directory:

```sh
mkdir -p ~/.local/bin
ln -sfn "$(pwd)/src/forge" ~/.local/bin/forge
```

Make sure `~/.local/bin` is on your `PATH` (add this to `~/.bashrc` if it isn't):

```sh
export PATH="$HOME/.local/bin:$PATH"
```

Then open a new terminal and run `forge check` from any project. On Windows, use WSL or MSYS2 with `gcc`, since the tool uses POSIX calls.

`forge init` creates:

```
my-project/
├── forge.ini        # project configuration
├── src/
│   └── main.c       # Hello World
└── build/           # compiled output
```

## ⚙️ Configuration

`forge.ini` is read before every command. Only the `[build]` keys below are used today:

```ini
[project]
name = my-project
version = 0.1.0
language = c

[build]
compiler = gcc
source = src/main.c
output = build/main
```

| Key      | Default        | Used by           |
| -------- | -------------- | ----------------- |
| `source` | `src/main.c`   | `build`, `check`  |
| `output` | `build/main`   | `build`, `run`    |

## 🧭 Commands

| Command        | What it does                                              |
| -------------- | --------------------------------------------------------- |
| `forge init`   | Runs `git init` and creates `forge.ini`, `src/`, `build/` |
| `forge build`  | `gcc <source> -o <output>`, prints elapsed time           |
| `forge run`    | Executes the output binary                                |
| `forge check`  | `gcc -fsyntax-only <source>`, prints elapsed time         |

Exit codes: `build` and `check` exit `1` when the compiler fails, so they work in CI and shell scripts.

## 🛠️ Project layout

```
forge/
├── src/forge.c   # the whole tool
├── forge.ini     # config for this repo (checks src/forge.c)
└── README.md
```

## 📝 Notes

- `check` runs `gcc` directly with an argument array (no shell), and rejects source paths beginning with `-`.
- Requires `gcc` on your `PATH`.

---

<p align="center"><sub>Built with C and a little bit of fire.</sub></p>
