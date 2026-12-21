#!/usr/bin/env bash
# Forge regression tests. Usage: tests/run.sh [path/to/forge]
# Builds throwaway projects inside one mktemp directory and checks forge's
# behaviour. Nothing outside that directory is modified.
set -u
FORGE=$(realpath "${1:-src/forge}")
WORK=$(mktemp -d)
[ -n "$WORK" ] && [ -d "$WORK" ] || { echo "cannot create temp dir"; exit 2; }
cleanup() { [ -n "$WORK" ] && [ -d "$WORK" ] && rm -rf -- "$WORK"; }
trap cleanup EXIT
PASS=0; FAIL=0; OUT=""; RC=0

ok()   { PASS=$((PASS+1)); }
bad()  { FAIL=$((FAIL+1)); echo "FAIL: $1"; [ -n "${2:-}" ] && echo "----- output -----" && echo "$OUT" | tail -15 && echo "------------------"; }
run()  { OUT=$("$FORGE" "$@" 2>&1); RC=$?; }
has()  { echo "$OUT" | grep -qF -- "$1" && ok || bad "expected output to contain: $1" 1; }
hasnt(){ echo "$OUT" | grep -qF -- "$1" && bad "output should not contain: $1" 1 || ok; }
rc()   { [ "$RC" = "$1" ] && ok || bad "expected exit code $1, got $RC ($2)" 1; }
exists(){ [ -e "$1" ] && ok || bad "expected to exist: $1"; }
absent(){ [ ! -e "$1" ] && ok || bad "expected to be absent: $1"; }
# Make every artifact older than every source so a later `touch` is decisive.
age() { local now; now=$(date +%s)
  find . -path ./.git -prune -o -type f \( -name '*.c' -o -name '*.h' \) -exec touch -d "@$((now-7200))" {} + 2>/dev/null
  [ -d build ] && find build -type f -exec touch -d "@$((now-3600))" {} +; true; }
newproj() { mkdir "$WORK/$1" && cd "$WORK/$1" || exit 1; }

# ---------------------------------------------------------------- scaffolding
cd "$WORK"
run new --bin demo; rc 0 "new --bin"
exists demo/forge.ini; exists demo/src/main.c; exists demo/.gitignore
exists demo/include; exists demo/tests; exists demo/build
run new demo; rc 1 "new over existing dir"
run new 9bad; rc 1 "invalid name"
run new 'a/b'; rc 1 "invalid name with slash"
cd demo; run init; rc 1 "init in existing project"; has "already a Forge project"
cd "$WORK"; run new --lib mylib; rc 0 "new --lib"
exists mylib/include/mylib.h; exists mylib/tests/test_mylib.c
grep -q 'type = lib' mylib/forge.ini && ok || bad "lib type in forge.ini"
mkdir existing && cd existing && echo 'int x;' > keep.c && run init; rc 0 "init in existing dir"
exists src/main.c; [ "$(cat keep.c)" = 'int x;' ] && ok || bad "init must not touch existing files"

# ------------------------------------------------------- multi-file + incremental
newproj multi
mkdir -p src/physics include
cat > include/util.h <<'EOF'
int add(int, int);
EOF
cat > src/util.c <<'EOF'
#include "util.h"
int add(int a, int b) { return a + b; }
EOF
cat > src/physics/util.c <<'EOF'
int pmul(int a, int b) { return a * b; }
EOF
cat > src/physics/collision.c <<'EOF'
int collide(int x) { return x * 2; }
EOF
cat > src/main.c <<'EOF'
#include <stdio.h>
#include "util.h"
int pmul(int, int); int collide(int);
int main(int argc, char **argv) {
  printf("%d %d argc=%d\n", add(1, 2) + pmul(2, 3), collide(4), argc);
  for (int i = 1; i < argc; i++) printf("arg[%d]=%s\n", i, argv[i]);
  return 7;
}
EOF
cat > forge.ini <<'EOF'
[project]
name = multi
[build]
source = src
output = build/multi
EOF
age
run build; rc 0 "first build"; has "compiled 4, up to date 0"
exists build/debug/obj/util.c.o; exists build/debug/obj/physics/util.c.o
exists build/debug/obj/physics/collision.c.o; exists build/debug/obj/physics/util.c.o.d
exists build/multi
age
run build --verbose; rc 0 "no-op build"; has "compiled 0, up to date 4"; hasnt "Linking"; has "up to date build/multi"
touch src/physics/collision.c
run build --verbose; has "compiled 1, up to date 3"; has "Compiling src/physics/collision.c"; has "Linking"
age
touch include/util.h
run build --verbose; has "compiled 2, up to date 2"; has "Compiling src/util.c"; has "Compiling src/main.c"
hasnt "Compiling src/physics"
age
sed -i 's#^output = .*#output = build/multi\ncflags = -DEXTRA=1#' forge.ini
run build; has "compiled 4, up to date 0"
age
run build; has "compiled 0, up to date 4"
# an interrupted compile leaves no stamp -> that file is retried
rm build/debug/obj/util.c.o.stamp
run build; has "compiled 1, up to date 3"
age
# deleted header must force a rebuild (and a clear error), not a silent skip
mv include/util.h include/util.h.off
run build; rc 1 "missing header"; has "failed to compile"
mv include/util.h.off include/util.h
run build; rc 0 "recovered after header restored"
age
# deleted source: orphan pruned, binary relinked
sed -i 's#collide(4)#4#; s#int collide(int);##' src/main.c
rm src/physics/collision.c
run build --verbose; rc 0 "delete source"; has "removed 1 orphaned object"; has "Linking"
absent build/debug/obj/physics/collision.c.o; absent build/debug/obj/physics/collision.c.o.d
age
# profiles: separate objects, relink on switch, no stale binary
run build --release; rc 0 "release build"; has "compiled 3, up to date 0"; has "[release]"
exists build/release/obj/util.c.o
age
run build --release; has "compiled 0, up to date 3"
run build --debug --verbose; has "compiled 0, up to date 3"; has "Linking"
run build --release --verbose; has "Linking"
run build --debug --release; rc 1 "conflicting profile flags"
age
run build --clean; rc 0 "build --clean"; has "compiled 3, up to date 0"
# run: args, exit code, clean stdout
age
"$FORGE" run -- "a b" 'c$d' >out.txt 2>err.txt; RC=$?; rc 7 "run exit code"
grep -q 'arg\[1\]=a b' out.txt && grep -q 'arg\[2\]=c\$d' out.txt && ok || bad "run args"
grep -qF 'Running' out.txt && bad "forge status leaked to stdout" || ok
grep -qF 'Running' err.txt && ok || bad "forge status should go to stderr"
# parallel and serial agree
run build -j 1 --clean; rc 0 "-j1"; has "compiled 3"
run build -j 4 --clean; rc 0 "-j4"; has "compiled 3"
run build -j 0; rc 1 "invalid -j"

# ------------------------------------------------------------ failure handling
newproj fail
mkdir src
printf '#include <stdio.h>\nint main(void){puts("ok");return 0;}\n' > src/main.c
printf 'int broken( {\n' > src/bad.c
printf '[build]\nsource = src\noutput = build/fail\n' > forge.ini
run build; rc 1 "failing compile"; has "failed to compile src/bad.c"; absent build/fail
run build; rc 1 "failure is retried"; has "Compiling src/bad.c"
rm src/bad.c
run build; rc 0 "builds after fix"; exists build/fail
run check; rc 0 "check ok"
printf 'int broken( {\n' > src/bad2.c
run check; rc 1 "check fails"

# ------------------------------------------------------- config and compilers
newproj cfg
mkdir src
cat > src/main.c <<'EOF'
#include <stdio.h>
int main(void) {
#ifdef GREETING
  puts(GREETING);
#endif
#ifdef REL
  puts("release-flag");
#endif
  return 0;
}
EOF
cat > forge.ini <<'EOF'
[build]
source = src/main.c
output = build/cfg
defines = GREETING='"hi there"'
[profile.release]
cflags = -O2 -DREL=1
EOF
run build; rc 0 "single-file source"
[ "$(./build/cfg)" = "hi there" ] && ok || bad "quoted define survives"
run build --release; rc 0 "release"
[ "$(./build/cfg)" = $'hi there\nrelease-flag' ] && ok || bad "profile cflags apply only to release"
run build; rc 0 "back to debug"
[ "$(./build/cfg)" = "hi there" ] && ok || bad "debug profile unaffected by release cflags"
printf '[build]\nsource = -evil\n' > forge.ini
run build; rc 1 "option-like source"
printf '[build]\nsource = nope\n' > forge.ini
run build; rc 1 "missing source"; has "does not exist"
printf '[build]\nsource = src/main.c\nbuild_dir = bd\noutput = out\ncompiler = gcc\n' > forge.ini
run build; rc 0 "output without directory"; exists bd/debug/obj/main.c.o; exists out
if command -v clang >/dev/null; then
  age; run build; has "compiled 0"
  printf '[build]\nsource = src/main.c\nbuild_dir = bd\noutput = out\ncompiler = clang\n' > forge.ini
  run build; rc 0 "clang build"; has "compiled 1"
fi
printf '[build]\ncompiler = no-such-cc\nsource = src\n' > forge.ini
run build; rc 1 "unknown compiler"; has "not found in PATH"

# --------------------------------------------------------------------- targets
newproj tgt
mkdir src
printf 'int shared(void){return 40;}\n' > src/shared.c
printf 'int shared(void);\nint main(void){return shared()+1;}\n' > src/editor.c
printf 'int shared(void);\nint main(void){return shared()+2;}\n' > src/server.c
cat > forge.ini <<'EOF'
[build]
source = src
[target.editor]
main = src/editor.c
output = build/editor
[target.server]
main = src/server.c
EOF
run target list; rc 0 "target list"; has "editor"; has "server"
run build; rc 0 "build all targets"; has "compiled 3"; exists build/editor; exists build/server
run target run server; rc 42 "target run exit code"
run target run editor; rc 41 "target run editor"
run run; rc 1 "ambiguous run"
run target build nope; rc 1 "unknown target"
age; touch src/shared.c
run target build editor --verbose; has "compiled 1"; hasnt "src/server.c"

# ------------------------------------------------------------------- lib + test
cd "$WORK/mylib"
run build; rc 0 "build lib"; exists build/libmylib.a
run run; rc 1 "cannot run lib"
run test; rc 0 "tests pass"; has "1 passed, 0 failed"
printf '#include "mylib.h"\nint main(void){return mylib_add(1,1)==3 ? 0 : 1;}\n' > tests/test_fail.c
run test; rc 1 "failing test"; has "FAIL  tests/test_fail.c"; has "1 passed, 1 failed"
rm tests/test_fail.c
cd "$WORK/demo"
run test; rc 0 "no tests"
newproj bintest
mkdir src tests
printf 'int dbl(int x){return x*2;}\n' > src/lib.c
printf 'int dbl(int);\nint main(void){return dbl(2);}\n' > src/main.c
printf 'int dbl(int);\n#include <stdio.h>\nint main(void){puts("hello-test");return dbl(3)==6?0:1;}\n' > tests/t.c
printf '[build]\nsource = src\n' > forge.ini
run test --verbose; rc 0 "tests link project objects but not main()"; has "hello-test"

# ----------------------------------------------------------------------- clean
newproj cln
mkdir src; echo 'int main(void){return 0;}' > src/main.c
printf '[build]\nsource = src\noutput = build/cln\n' > forge.ini
run build; run clean; rc 0 "clean"; absent build/debug; absent build/cln; exists src/main.c; exists forge.ini
run build; run clean --all; rc 0 "clean --all"; absent build; exists src/main.c
for bd in . .. / src; do
  printf '[build]\nsource = src\nbuild_dir = %s\n' "$bd" > forge.ini
  run clean --all; rc 1 "refuse build_dir=$bd"; exists src/main.c; exists forge.ini
done
printf '[build]\nsource = src\noutput = src/main.c\n' > forge.ini
run clean; rc 1 "refuse to delete a source file as output"; exists src/main.c

# ------------------------------------------------------------------ dependencies
newproj app
mkdir -p src
D="$WORK/deps"
mkdir -p "$D/libmath/src" "$D/libmath/include" "$D/libbase/src" "$D/libbase/include"
cat > "$D/libbase/forge.ini" <<'EOF'
[project]
name = libbase
type = lib
[build]
source = src
EOF
printf 'int base_two(void);\n' > "$D/libbase/include/base.h"
printf '#include "base.h"\nint base_two(void){return 2;}\n' > "$D/libbase/src/base.c"
cat > "$D/libmath/forge.ini" <<'EOF'
[project]
name = libmath
type = lib
[build]
source = src
[dependencies]
libbase = path:../libbase
EOF
printf 'int math_four(void);\n' > "$D/libmath/include/math4.h"
printf '#include "math4.h"\n#include "base.h"\nint math_four(void){return base_two()*2;}\n' > "$D/libmath/src/m.c"
printf '#include "math4.h"\nint main(void){return math_four()+1;}\n' > src/main.c
printf '[project]\nname = app\n[build]\nsource = src\noutput = build/app\n[dependencies]\nlibmath = path:%s/libmath\n' "$D" > forge.ini
run build; rc 0 "transitive path dependencies"; has "Dependency libmath"
run run; rc 5 "dependency code is linked"
run tree; rc 0 "tree"; has "libmath"; has "libbase"
run deps; rc 0 "deps"; has "libmath"
# cycle: libbase -> app -> libmath -> libbase
printf '[dependencies]\napp = path:%s\n' "$WORK/app" >> "$D/libbase/forge.ini"
run build; rc 1 "cycle detected"; has "cycle"
sed -i '/^\[dependencies\]/,$d' "$D/libbase/forge.ini"
# non-library dependency is rejected
mkdir -p "$D/notlib/src"; echo 'int main(void){return 0;}' > "$D/notlib/src/main.c"
printf '[project]\nname = notlib\n[build]\nsource = src\n' > "$D/notlib/forge.ini"
run add notlib "path:$D/notlib"; rc 0 "forge add"; has "Added dependency"
run build; rc 1 "bin dependency rejected"; has "not a library"
run remove notlib; rc 0 "forge remove"
grep -q notlib forge.ini && bad "remove should delete the line" || ok
run add libmath "path:$D/libmath"; rc 1 "duplicate add"
run add 'bad name' x; rc 1 "invalid dep name"
run build; rc 0 "builds again after remove"

# git dependency from a local repository (no network)
G="$WORK/gitrepo"; mkdir -p "$G/src" "$G/include"
printf '[project]\nname = gl\ntype = lib\n[build]\nsource = src\n' > "$G/forge.ini"
printf 'int gval(void);\n' > "$G/include/gl.h"
printf '#include "gl.h"\nint gval(void){return 10;}\n' > "$G/src/g.c"
( cd "$G" && git init -q && git add -A && git -c user.email=t@t -c user.name=t commit -qm one && git tag v1 ) >/dev/null 2>&1
newproj gapp
mkdir src
printf '#include "gl.h"\nint main(void){return gval();}\n' > src/main.c
printf '[build]\nsource = src\noutput = build/gapp\n[dependencies]\ngl = git:file://%s#v1\n' "$G" > forge.ini
run build; rc 0 "git dependency"; has "Fetching gl"; exists forge.lock; exists .forge/deps/gl
run run; rc 10 "git dep linked"
SHA1=$(awk '$1=="gl"{print $2}' forge.lock)
[ -n "$SHA1" ] && ok || bad "lock has sha"
( cd "$G" && printf '#include "gl.h"\nint gval(void){return 11;}\n' > src/g.c && git -c user.email=t@t -c user.name=t commit -qam two ) >/dev/null 2>&1
run build; rc 0 "locked build ignores new upstream commit"; hasnt "Updating"
run run; rc 10 "still pinned to v1"
printf '[build]\nsource = src\noutput = build/gapp\n[dependencies]\ngl = git:file://%s\n' "$G" > forge.ini
run update; rc 0 "update"; has "forge.lock rewritten"
SHA2=$(awk '$1=="gl"{print $2}' forge.lock)
[ "$SHA1" != "$SHA2" ] && ok || bad "update should move the pin"
run build; rc 0 "build after update"
run run; rc 11 "updated dep rebuilt and linked"
# integrity: a bogus pinned commit is rejected
sed -i 's/^gl [0-9a-f]*/gl 0000000000000000000000000000000000000000/' forge.lock
run build; rc 1 "bogus lock sha rejected"
rm -r .forge; rm forge.lock
run build; rc 0 "re-fetch from scratch"

# -------------------------------------------------------------------- fmt / lint
newproj fmt
mkdir src; printf 'int   main( void ){return    0;}\n' > src/main.c
printf '[build]\nsource = src\n' > forge.ini
if command -v clang-format >/dev/null; then
  run fmt --check; rc 1 "fmt --check finds differences"
  run fmt; rc 0 "fmt"
  run fmt --check; rc 0 "fmt --check after fmt"
fi
OUT=$(PATH=/nonexistent "$FORGE" fmt 2>&1); RC=$?; rc 1 "fmt without clang-format"; has "clang-format not found"
run lint; has "compiler warnings"

# ------------------------------------------------------- compiler selection + CMake
# PATH containing only the named tools (plus what a compiler/cmake needs).
mktools() { local d="$WORK/tools-$1"; shift; mkdir -p "$d"
  for t in "$@"; do local p; p=$(command -v "$t") && ln -sf "$p" "$d/$t"; done; echo "$d"; }
BASE="sh uname ld ld.bfd ld.lld as ar ranlib nm strip cc c++ make cat rm mkdir ln sed"
EMPTY="$WORK/empty-path"; mkdir -p "$EMPTY"
NO_NINJA=$(mktools nonin cmake clang clang++ gcc g++ $BASE)
CMAKE_ONLY=$(mktools cmakeonly cmake)
CP='project(demo C)
add_executable(app src/main.c)'

newproj cc1; mkdir src
echo 'int main(void){return 3;}' > src/main.c
printf '[build]\nsource = src\noutput = build/app\n' > forge.ini
run build --verbose; rc 0 "native, no compiler setting"; has "clang -Wall"
run info; has "selected cc  clang (default)"; has "native (Forge)"
printf '[compiler]\ntype = gcc\n[build]\nsource = src\noutput = build/app\n' > forge.ini
run build --verbose; rc 0 "native gcc via [compiler]"; has "gcc -Wall"; has "Compiling src/main.c"
run info; has "selected cc  gcc"
printf '[build]\ncompiler = gcc\nsource = src\noutput = build/app\n' > forge.ini
run info; has "selected cc  gcc"
printf '[compiler]\ntype = tcc\n' > forge.ini
run build; rc 1 "invalid compiler type"; has "must be 'clang' or 'gcc'"
printf '[compiler]\ntype = gcc\n[build]\nsource = src\noutput = build/app\n' > forge.ini
OUT=$(PATH="$EMPTY" "$FORGE" build 2>&1); RC=$?; rc 1 "missing selected compiler"; has "gcc' not found in PATH (selected in forge.ini)"
printf '[build]\nsource = src\noutput = build/app\n' > forge.ini
OUT=$(PATH="$EMPTY" "$FORGE" build 2>&1); RC=$?; rc 1 "missing default clang"; has "clang is Forge's default"

if command -v clang >/dev/null && command -v gcc >/dev/null; then
  printf '[build]\nsource = src\noutput = build/app\n' > forge.ini
  run compare; rc 0 "compare compilers"; has "clang"; has "gcc"; has "Recommendation"
  absent build/compare
  OUT=$(PATH="$EMPTY" "$FORGE" compare 2>&1); RC=$?; rc 1 "compare without compilers"; has "neither clang nor gcc"
fi

if command -v cmake >/dev/null && command -v clang >/dev/null && command -v gcc >/dev/null; then
  # CMake project: detected automatically even though src/ holds .c files.
  newproj cm1; mkdir src
  echo 'int main(void){return 5;}' > src/main.c
  printf 'cmake_minimum_required(VERSION 3.13)\n%s\n' "$CP" > CMakeLists.txt
  printf '[project]\nname = cm1\n' > forge.ini
  run build; rc 0 "cmake build, default clang"; has "Configuring CMake project (clang"
  grep -q 'CMAKE_C_COMPILER:STRING=.*clang' build/cmake/debug/CMakeCache.txt && ok || bad "clang passed to CMake"
  ./build/cmake/debug/app; [ $? = 5 ] && ok || bad "cmake-built binary runs"
  run info; has "CMake (CMakeLists.txt found)"
  command -v ninja >/dev/null && { grep -q 'CMAKE_GENERATOR:INTERNAL=Ninja' build/cmake/debug/CMakeCache.txt && ok || bad "Ninja generator preferred"; }
  run build; rc 0 "cmake rebuild"; hasnt "Configuring"
  run build --release; rc 0 "cmake release"; exists build/cmake/release/app
  run run -- x "y z"; rc 5 "run on cmake project returns program exit code"; has "Running build/cmake/debug/app"
  run test; rc 1 "test on cmake project"; has "CMake project"
  # Switch compiler after configuration: refused with an explanation.
  printf '[compiler]\ntype = gcc\n' > forge.ini
  run build; rc 1 "compiler switch on configured dir"; has "forge clean"; has "configured with"
  run clean; rc 0 "clean cmake"; absent build/cmake
  run build; rc 0 "cmake build with gcc after clean"
  grep -q 'CMAKE_C_COMPILER:STRING=.*\(gcc\|cc\)$' build/cmake/debug/CMakeCache.txt && ok || bad "gcc passed to CMake"
  printf '[compiler]\ntype = clang\n' > forge.ini
  run build; rc 1 "switch back refused"
  # Failures.
  printf 'cmake_minimum_required(VERSION 3.13)\nproject(demo C)\nadd_executable(app missing.c)\n' > CMakeLists.txt
  run clean; run build; rc 1 "cmake configuration failure"; has "CMake configuration failed"
  printf 'cmake_minimum_required(VERSION 3.13)\n%s\n' "$CP" > CMakeLists.txt
  echo 'int main(void){ return undefined_fn(); }' > src/main.c
  run clean; run build; rc 1 "cmake compile failure"; has "CMake build failed"
  # No cmake / no compiler.
  OUT=$(PATH="$EMPTY" "$FORGE" build 2>&1); RC=$?; rc 1 "cmake missing"; has "'cmake' is not installed"
  printf '[compiler]\ntype = gcc\n' > forge.ini
  OUT=$(PATH="$CMAKE_ONLY" "$FORGE" build 2>&1); RC=$?; rc 1 "cmake project, compiler missing"; has "selected in forge.ini"
  # No Ninja: falls back to Makefiles.
  echo 'int main(void){return 6;}' > src/main.c
  printf '[compiler]\ntype = gcc\n' > forge.ini
  run clean
  OUT=$(PATH="$NO_NINJA" "$FORGE" build 2>&1); RC=$?; rc 0 "cmake without ninja"
  grep -q 'CMAKE_GENERATOR:INTERNAL=Unix Makefiles' build/cmake/debug/CMakeCache.txt && ok || bad "Makefile generator without ninja"

  # Paths with spaces (cmake and native).
  newproj "sp ace cm"; mkdir src
  echo 'int main(void){return 8;}' > src/main.c
  printf 'cmake_minimum_required(VERSION 3.13)\n%s\n' "$CP" > CMakeLists.txt
  run build; rc 0 "cmake in path with spaces"
  ./build/cmake/debug/app; [ $? = 8 ] && ok || bad "binary from spaced cmake dir"
  newproj "sp ace native"; mkdir src
  echo 'int main(void){return 9;}' > src/main.c
  printf '[build]\nsource = src\noutput = build/app\n' > forge.ini
  run build; rc 0 "native in path with spaces"
  run run; rc 9 "run in path with spaces"
else
  echo "SKIP: cmake/clang/gcc not all installed; CMake tests not run"
fi

# ---------------------------------------------------------------------- colour
cd "$WORK/cc1"; printf '[build]\nsource = src\noutput = build/app\ncompiler = gcc\n' > forge.ini
run clean
OUT=$(FORGE_COLOR=always "$FORGE" build 2>&1); RC=$?; rc 0 "coloured build"
echo "$OUT" | grep -q $'\033\\[32mBuild finished' && ok || bad "green success line" 1
echo "$OUT" | grep -q $'\033\\[1;36m[0-9.]*s' && ok || bad "highlighted time" 1
printf '[build]\nsource = nope\n' > forge.ini
OUT=$(FORGE_COLOR=always "$FORGE" build 2>&1); RC=$?; rc 1 "coloured error"
echo "$OUT" | grep -q $'\033\\[31mforge:' && ok || bad "red error line" 1
OUT=$(NO_COLOR=1 FORGE_COLOR= "$FORGE" build 2>&1); echo "$OUT" | grep -q $'\033' && bad "NO_COLOR ignored" 1 || ok
run build; echo "$OUT" | grep -q $'\033' && bad "colour leaked into non-tty output" 1 || ok

# ------------------------------------------------------------------------ misc
run --version; has "forge"
run bogus; rc 1 "unknown command"
run build --nope; rc 1 "unknown option"
run info; rc 0 "info"

echo
echo "passed: $PASS  failed: $FAIL"
[ "$FAIL" = 0 ]
