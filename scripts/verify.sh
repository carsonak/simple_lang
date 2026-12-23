#!/bin/bash
# Every check a change must pass before it is merged. Run it with `mise run verify`.
#
# Usage: scripts/verify.sh [ctest arguments]
#   SHORT=1     the short checks, which take at most 15 minutes on one machine for each part:
#               style files docs short short-language short-gcc lint. `mise run ci` sets it.
#   PARTS="<part>..."  only these parts, in this order (default: all but the short ones):
#     style     the format of all code, scripts and settings
#     files     mistakes in everything but C++: scripts, the workflow, data, Markdown
#     docs      the documentation of the C++ code, with Doxygen
#     lint      mistakes in the changed C++ sources, with clang-tidy
#     debug     build with sanitizers, and its tests
#     programs  compiled programs with --asan and --race; needs the debug build
#     portable  the runtime as other systems need it: with a malloc that aligns to 8 bytes, and
#               type-checked as 32-bit code; needs the debug build
#     gcc       the debug build and its tests with the second compiler
#     release   the optimised build and its tests
#     short     a build with AddressSanitizer only, and the tests of the C++ code that the changes
#               concern, but for the fuzzers
#     short-language
#               the same build, and those tests that compile programs in the language: tests/lang,
#               the examples in documents, and std; and tests/lang/coroutines with --race
#     short-gcc both with the second compiler, and no sanitizer
#     counts    instructions that the kernels take; needs the release build
#   QUICK=1     run the debug tests once instead of three times
#   STRICT=1    a missing program is a failure, instead of skipping what needs it
#   CHANGED_SINCE=<rev>  what counts as changed, for clang-tidy and the short tests: what differs
#               from this (default main); empty for everything
#   CXX=<c++>   compiler of the debug and release presets (default clang++-21)
# Logs go to build/verify. Exit status: 0 when every check passed, 1 otherwise.
# shellcheck disable=SC2329 # the loop at the end calls each part_... by its name
set -u
cd "$(dirname "$0")/.." || exit 1
logs="$PWD/build/verify"
mkdir -p "$logs"
export CXX="${CXX:-clang++-21}"
quick="${QUICK:-0}"
failed=0
full_parts="style files docs lint debug programs portable gcc release counts"
short_parts="style files docs short short-language short-gcc lint"
if [[ "${SHORT:-0}" == 1 ]]; then
  parts="${PARTS:-$short_parts}"
else
  parts="${PARTS:-$full_parts}"
  # A finding in a source that includes a changed header matters as well
  export LINT_INCLUDERS=1
fi
export CHANGED_SINCE="${CHANGED_SINCE-main}"

say() { printf '%-9s %s\n' "$1" "$2"; }

# check <name> <log> <command...>: runs a command and keeps its output in a log
check() {
  local name="$1" log="$logs/$2.log"
  shift 2
  if "$@" > "$log" 2>&1; then
    say ok "$name"
    # What a script left out
    sed -n 's/^skipped /skipped   /p' "$log"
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
    if [[ "$i" -gt 1 ]]; then
      extra=(--schedule-random)
      offset=$(((i - 1) * 1000))
    fi
    check "test $name, run $i of $runs" "test-$name-$i" \
      env SLANG_FUZZ_SEED_OFFSET="$offset" \
      ctest --preset "$name" "${ctest_args[@]}" "${extra[@]}"
  done
}

ctest_args=("$@")
if [[ $# == 0 ]]; then ctest_args=(-j "$(nproc)"); fi
debug_runs=3
if [[ "$quick" == 1 ]]; then debug_runs=1; fi

# sanitized <flag>: runs compiled programs under AddressSanitizer or
# ThreadSanitizer
sanitized() {
  local flag="$1" tests=debug/tests/lang/slang_lang_tests
  check "tests/lang with $flag" "lang$flag" "$tests" "$flag" tests/lang
  check "examples with $flag" "examples$flag" \
    "$tests" "$flag" --examples docs std README.md
  check "std with $flag" "std$flag" debug/tools/slangc/slangc test "$flag" std
}

part_style() {
  check "formatting" format scripts/format.sh --check
}

part_files() { check "scripts, data and Markdown" files scripts/lint_files.sh; }

part_lint() { check "clang-tidy" lint scripts/lint.sh; }

part_debug() { preset debug "$debug_runs"; }

part_programs() {
  sanitized --asan
  sanitized --race
}

part_portable() {
  check "build the runtime for a malloc of 8 bytes" build-malloc8 \
    cmake --build --preset debug --target test_runtime_malloc8 &&
    check "memory of the runtime, with a malloc of 8 bytes" malloc8 debug/tests/test_runtime_malloc8
  check "the runtime as 32-bit code" 32bit scripts/check_32bit.sh
}

# with_gcc <preset> <function> [arguments]: calls the function with the preset if it can
with_gcc() {
  if command -v g++-15 > /dev/null; then
    "$2" "$1" "${@:3}"
  elif [[ "${STRICT:-0}" == 1 ]]; then
    say FAILED "$1: g++-15 is not installed"
    failed=1
  else
    say skipped "$1: g++-15 is not installed"
  fi
}

part_gcc() { with_gcc debug-gcc preset 1; }

# short <preset> <share>: builds and runs the tests that the changes concern, see
# scripts/affected_tests.py, also for the share: language, parts or all. Returns 1 when there are
# none, or when something failed.
short() {
  local name="$1" share="$2" build="build/$1" since="$CHANGED_SINCE" targets=()
  local log="$1-$2" list="$logs/tests-$1-$2.txt"
  if ! git merge-base HEAD "$since" > /dev/null 2>&1; then since=""; fi
  check "configure $name" "configure-$name" cmake --preset "$name" || return
  mapfile -t targets < <(scripts/affected_tests.py targets "$share" "$build" "$since" || echo failed)
  if [[ "${#targets[@]}" == 0 || -z "${targets[0]}" ]]; then
    say skipped "$log: no test is concerned by what differs from $since"
    return 1
  fi
  check "build $log, ${#targets[@]} programs" "build-$log" \
    cmake --build --preset "$name" --target "${targets[@]}" || return
  check "tests of $log" "select-$log" bash -c \
    'scripts/affected_tests.py tests "$1" "$2" "$3" > "$4"' _ "$share" "$build" "$since" "$list" ||
    return
  check "test $log, $(wc -l < "$list") tests that the changes concern" "test-$log-1" \
    ctest --preset "$name" "${ctest_args[@]}" --no-tests=error --tests-from-file "$list"
}

part_short() { short short parts; }

part_short-language() {
  short short language || return 0
  check "tests/lang/coroutines with --race" short-race \
    build/short/tests/lang/slang_lang_tests --race tests/lang/coroutines
}

part_short-gcc() { with_gcc short-gcc short all; }

# Without precompiled headers, so that every file includes what it uses
part_release() { preset release 1 -DCMAKE_DISABLE_PRECOMPILE_HEADERS=ON; }

part_counts() { check "instruction counts" counts benchmarks/kernels/count.py; }

part_docs() { check "documentation" doxygen doxygen Doxyfile; }

for part in $parts; do
  if ! declare -F "part_$part" > /dev/null; then
    echo "there is no part '$part'; see the top of scripts/verify.sh" >&2
    exit 1
  fi
  "part_$part"
done

exit "$failed"
