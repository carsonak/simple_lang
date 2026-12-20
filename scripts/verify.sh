#!/bin/bash
# Every check a change must pass before it is merged: both compilers, the release
# build, compiled programs with sanitizers, the instructions that the kernels take,
# and the documentation. Run it with `mise run verify`.
#
# Usage: scripts/verify.sh [ctest arguments]
#   QUICK=1     run the debug tests once instead of three times
#   CXX=<c++>   compiler of the debug and release presets (default clang++-21)
# Logs go to build/verify. Exit status: 0 when every check passed, 1 otherwise.
set -u
cd "$(dirname "$0")/.." || exit 1
logs="$PWD/build/verify"
mkdir -p "$logs"
export CXX="${CXX:-clang++-21}"
quick="${QUICK:-0}"
failed=0

say() { printf '%-9s %s\n' "$1" "$2"; }

# check <name> <log> <command...>: runs a command and keeps its output in a log
check() {
  local name="$1" log="$logs/$2.log"
  shift 2
  if "$@" > "$log" 2>&1; then
    say ok "$name"
  else
    say FAILED "$name, see $log"
    tail -n 25 "$log"
    failed=1
    return 1
  fi
}

# preset <name> <runs> [cmake arguments]: configures, builds and tests a preset.
# Tests run more than once to find the ones that pass only sometimes.
# Run 1 uses CTest COST ordering and baseline fuzz seeds (offset 0); later runs
# randomize test order and shift fuzz seeds so each run checks fresh programs.
preset() {
  local name="$1" runs="$2" i
  shift 2
  check "configure $name" "configure-$name" cmake --preset "$name" "$@" || return
  check "build $name" "build-$name" cmake --build --preset "$name" || return
  for i in $(seq "$runs"); do
    local extra=() offset=0
    if [ "$i" -gt 1 ]; then
      extra=(--schedule-random)
      offset=$(((i - 1) * 1000))
    fi
    check "test $name, run $i of $runs" "test-$name-$i" \
      env SLANG_FUZZ_SEED_OFFSET="$offset" \
      ctest --preset "$name" "${ctest_args[@]}" "${extra[@]}"
  done
}

ctest_args=("$@")
if [ $# = 0 ]; then ctest_args=(-j "$(nproc)"); fi
debug_runs=3
if [ "$quick" = 1 ]; then debug_runs=1; fi

# sanitized <flag>: runs compiled programs under AddressSanitizer or
# ThreadSanitizer
sanitized() {
  local flag="$1" tests=debug/tests/lang/slang_lang_tests
  check "tests/lang with $flag" "lang$flag" "$tests" "$flag" tests/lang
  check "examples with $flag" "examples$flag" \
    "$tests" "$flag" --examples docs std README.md
  check "std with $flag" "std$flag" debug/tools/slangc/slangc test "$flag" std
}

preset debug "$debug_runs"
sanitized --asan
sanitized --race
if command -v g++-15 > /dev/null; then
  preset debug-gcc 1
else
  say skipped "debug-gcc: g++-15 is not installed"
fi
# Without precompiled headers, so that every file includes what it uses
preset release 1 -DCMAKE_DISABLE_PRECOMPILE_HEADERS=ON
check "instruction counts" counts benchmarks/kernels/count.py
check "documentation" doxygen doxygen Doxyfile

exit $failed
