#!/bin/bash
# Every check a change must pass before it is merged. Run it with `mise run verify`.
#
# First comes what builds nothing, then every build, and only then the tests. So a mistake that a
# compiler finds is not reported an hour later, after the tests of another build.
#
# Usage: scripts/verify.sh [ctest arguments]
#   SHORT=1     the short checks, which take at most 15 minutes on one machine for each part:
#               style files docs short short-language short-gcc lint. `mise run ci` sets it.
#   PARTS="<part>..."  only these parts (default: all but the short ones):
#     style     the format of all code, scripts and settings
#     files     mistakes in everything but C++: scripts, the workflow, data, Markdown
#     docs      the documentation of the C++ code, with Doxygen
#     debug     build with sanitizers, and its tests
#     timing    by the debug build, twice more those tests that may end in another way although
#               nothing has changed, with more of them at once than cores
#     programs  compiled programs with --asan and --race, by the debug build
#     portable  the runtime as other systems need it: with a malloc that aligns to 8 bytes, and
#               type-checked as 32-bit code
#     gcc       a build with the second compiler, without sanitizers, and its tests
#     release   the optimised build and its tests
#     stress    the coroutine programs again and again, with more threads than cores, for what
#               goes wrong only now and then; by the release build
#     lint      mistakes in the changed C++ sources, with clang-tidy
#     counts    instructions that the kernels take, by the release build
#     short     a build with AddressSanitizer only, and the tests of the C++ code that the changes
#               concern, but for the fuzzers
#     short-language
#               the same build, and those tests that compile programs in the language: tests/lang,
#               the examples in documents, and std; and tests/lang/coroutines with --race
#     short-gcc both with the second compiler, and no sanitizer
#     gcc-sanitizers
#               a build with GCC and its sanitizers, and its tests: before a release, and on
#               GitHub with the full checks
#   SLANG_TEST_KEY=<n>  the key of an earlier run, to repeat it: the same random programs, and the
#               same order of tests. Each run otherwise takes a new one and prints it
#   QUICK=1     repeat no tests
#   KEEP_GOING=1  run the tests although something before them has failed
#   STRICT=1    a missing program is a failure, instead of skipping what needs it
#   CHANGED_SINCE=<rev>  what counts as changed, for clang-tidy and the short tests: what differs
#               from this (default main); empty for everything
#   CXX=<c++>   compiler of the debug and release presets (default clang++-21)
# Logs go to build/verify. Exit status: 0 when every check passed, 1 otherwise.
# shellcheck disable=SC2329 # stage() calls each build_... and test_... by its name
set -u
cd "$(dirname "$0")/.." || exit 1
logs="$PWD/build/verify"
mkdir -p "$logs"
export CXX="${CXX:-clang++-21}"
failed=0
full_parts="style files docs debug timing programs portable gcc release stress lint counts"
short_parts="style files docs short short-language short-gcc lint"
if [[ "${SHORT:-0}" == 1 ]]; then
  parts="${PARTS:-$short_parts}"
else
  parts="${PARTS:-$full_parts}"
  # A finding in a source that includes a changed header matters as well
  export LINT_INCLUDERS=1
fi
export CHANGED_SINCE="${CHANGED_SINCE-main}"
ctest_args=("$@")
if [[ $# == 0 ]]; then ctest_args=(-j "$(nproc)"); fi

# Everything random starts from this number, see docs/testing.md
export SLANG_TEST_KEY="${SLANG_TEST_KEY:-$((RANDOM * 32768 + RANDOM + 1))}"
readonly key="$SLANG_TEST_KEY"

say() { printf '%-9s %s\n' "$1" "$2"; }

# describe_machine: what decides which code of the tests runs. A test of the processor's own
# instructions passes without them too, so the log has to say whether there are any.
describe_machine() {
  local features
  features="$(sed -n '/^\(flags\|Features\)[[:space:]]*:/ { s/^[^:]*: *//; p; q; }' /proc/cpuinfo 2> /dev/null |
    tr ' ' '\n' | grep -xE 'aes|pmull|sha2|sha_ni|asimddp|sve2?|avx2|avx512f|vaes|pclmulqdq' | tr '\n' ' ')" || true
  printf '%s, %s cores, pages of %s bytes, processor features: %s' "$(uname -m)" "$(nproc)" \
    "$(getconf PAGESIZE)" "${features:-none of interest}"
}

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
    # The errors of a build that went on after them are not at its end
    grep -E '(^|[ :])error: ' "$log" | sort -u | head -n 25 || true
    tail -n 25 "$log"
    failed=1
    return 1
  fi
}

# build <preset>: configures and builds it, unless another part has done so already
declare -A built=()
build() {
  local name="$1"
  if [[ -n "${built[$name]:-}" ]]; then return; fi
  built[$name]=no
  # A build directory remembers this option, and older versions of this script set it
  check "configure $name" "configure-$name" \
    cmake --preset "$name" -DCMAKE_DISABLE_PRECOMPILE_HEADERS=OFF || return
  # -k 0 goes on after an error, so that one run names all of them
  check "build $name" "build-$name" cmake --build --preset "$name" -- -k 0 || return
  built[$name]=yes
}

# run_tests <preset> <key> <log> <what> [arguments for CTest]: runs tests in an order that the key
# decides. How many of them run at once is up to the machine, so the key does not repeat what
# depends on that.
run_tests() {
  local name="$1" number="$2" log="$3" what="$4"
  shift 4
  if [[ "${built[$name]:-no}" != yes ]]; then
    say skipped "test $what: it was not built"
    return 1
  fi
  if ! check "test $what" "test-$log" env SLANG_TEST_KEY="$number" ctest --preset "$name" \
    "${ctest_args[@]}" --schedule-random --schedule-random-seed "$number" "$@"; then
    say "" "to repeat a test: SLANG_TEST_KEY=$number ctest --preset $name -R '^<its name>\$'"
    return 1
  fi
}

# has_gcc: whether the second compiler is there. Only the build complains when it is not.
has_gcc() { command -v g++-15 > /dev/null; }

# build_with_gcc <function> <argument...>: calls the function if GCC is there
build_with_gcc() {
  if has_gcc; then
    "$@"
  elif [[ "${STRICT:-0}" == 1 ]]; then
    say FAILED "the build with GCC: g++-15 is not installed"
    failed=1
  else
    say skipped "the build with GCC: g++-15 is not installed"
  fi
}

# sanitized <flag>: runs compiled programs under AddressSanitizer or
# ThreadSanitizer
sanitized() {
  local flag="$1" tests=debug/tests/lang/slang_lang_tests
  check "tests/lang with $flag" "lang$flag" "$tests" "$flag" tests/lang
  check "examples with $flag" "examples$flag" \
    "$tests" "$flag" --examples docs std README.md
  check "std with $flag" "std$flag" debug/tools/slangc/slangc test "$flag" std
}

look_style() { check "formatting" format scripts/format.sh --check; }

look_files() { check "scripts, data and Markdown" files scripts/lint_files.sh; }

look_docs() { check "documentation" doxygen doxygen Doxyfile; }

build_debug() { build debug; }

test_debug() { run_tests debug "$key" debug-1 debug; }

build_timing() { build debug; }

# The repeated tests get the same key: what differs is only how the system schedules threads. There
# are more of them at once than cores, since some mistakes only show on a busy machine. That takes
# about 6 GB of memory, so this is a part of its own, which another machine can take.
test_timing() {
  local run
  if [[ "${QUICK:-0}" == 1 ]]; then return; fi
  for run in 2 3; do
    run_tests debug "$key" "debug-$run" "debug, run $run of what depends on timing" \
      -L '^timing$' --no-tests=error -j "$((2 * $(nproc)))"
  done
}

build_programs() { build debug; }

test_programs() {
  sanitized --asan
  sanitized --race
}

build_portable() {
  build debug
  if [[ "${built[debug]}" == yes ]]; then
    check "build the runtime for a malloc of 8 bytes" build-malloc8 \
      cmake --build --preset debug --target test_runtime_malloc8
  fi
  check "the runtime as 32-bit code" 32bit scripts/check_32bit.sh
}

test_portable() {
  check "memory of the runtime, with a malloc of 8 bytes" malloc8 debug/tests/test_runtime_malloc8
}

# The other builds get keys of their own, far enough apart for the thousands of numbers that the
# simulator takes, and so they try other programs. Its exhaustive search finds the same in each.

# Without sanitizers, and in the build directory of the short checks. GCC finds mistakes while it
# compiles; its sanitizers take three times as long, and have found nothing that Clang's had not.
build_gcc() { build_with_gcc build short-gcc; }

test_gcc() {
  if ! has_gcc; then return; fi
  SLANG_SIM_RANDOM_ONLY=1 run_tests short-gcc "$((key + 100000))" gcc gcc
}

build_gcc-sanitizers() { build_with_gcc build debug-gcc; }

test_gcc-sanitizers() {
  if ! has_gcc; then return; fi
  SLANG_SIM_RANDOM_ONLY=1 run_tests debug-gcc "$((key + 300000))" gcc-sanitizers \
    "gcc with sanitizers"
}

build_release() { build release; }

test_release() { SLANG_SIM_RANDOM_ONLY=1 run_tests release "$((key + 200000))" release release; }

build_stress() { build release; }

# Without a sanitizer, whose checks put the threads in an order of their own
test_stress() {
  check "coroutine programs, 20 rounds" stress release/tests/lang/slang_lang_tests \
    -j$((2 * $(nproc))) --rounds=20 tests/lang/coroutines
}

# clang-tidy compiles each source as well, and comes last because it takes longest. What did not
# compile above does not here either.
build_lint() {
  if [[ "$failed" == 1 && "${KEEP_GOING:-0}" != 1 ]]; then
    say skipped "clang-tidy: something before it failed (KEEP_GOING=1 runs it all the same)"
  else
    check "clang-tidy" lint scripts/lint.sh
  fi
}

build_counts() { build release; }

test_counts() { check "instruction counts" counts benchmarks/kernels/count.py; }

# build_short_tests <preset> <share>: builds the tests that the changes concern, see
# scripts/affected_tests.py, also for the share: language, parts or all. The list of them goes
# beside the logs, for test_short_tests; it is empty when there are none.
build_short_tests() {
  local name="$1" share="$2" build="build/$1" since="$CHANGED_SINCE" targets=()
  local log="$1-$2" list="$logs/tests-$1-$2.txt"
  : > "$list"
  if ! git merge-base HEAD "$since" > /dev/null 2>&1; then since=""; fi
  check "configure $name" "configure-$name" cmake --preset "$name" || return
  mapfile -t targets < <(scripts/affected_tests.py targets "$share" "$build" "$since" || echo failed)
  if [[ "${#targets[@]}" == 0 || -z "${targets[0]}" ]]; then
    say skipped "$log: no test is concerned by what differs from $since"
    return
  fi
  check "build $log, ${#targets[@]} programs" "build-$log" \
    cmake --build --preset "$name" --target "${targets[@]}" || return
  check "tests of $log" "select-$log" bash -c \
    'scripts/affected_tests.py tests "$1" "$2" "$3" > "$4"' _ "$share" "$build" "$since" "$list" ||
    return
  built[$name]=yes
}

# test_short_tests <preset> <share>: runs the tests that build_short_tests has listed, if any
test_short_tests() {
  local name="$1" log="$1-$2" list="$logs/tests-$1-$2.txt"
  if [[ ! -s "$list" ]]; then return; fi
  run_tests "$name" "$key" "$log" "$log, $(wc -l < "$list") tests that the changes concern" \
    --no-tests=error --tests-from-file "$list"
}

build_short() { build_short_tests short parts; }

test_short() { test_short_tests short parts; }

build_short-language() { build_short_tests short language; }

test_short-language() {
  if [[ ! -s "$logs/tests-short-language.txt" ]]; then return; fi
  test_short_tests short language
  check "tests/lang/coroutines with --race" short-race \
    build/short/tests/lang/slang_lang_tests --race tests/lang/coroutines
}

build_short-gcc() { build_with_gcc build_short_tests short-gcc all; }

test_short-gcc() {
  if ! has_gcc; then return; fi
  SLANG_SIM_RANDOM_ONLY=1 test_short_tests short-gcc all
}

# stage <name>: calls what the parts do at this stage, if anything
stage() {
  local part
  for part in $parts; do
    if [[ "$1" == test && "$failed" == 1 && "${KEEP_GOING:-0}" != 1 ]]; then
      if declare -F "test_$part" > /dev/null; then
        say skipped "tests of $part: something before them failed (KEEP_GOING=1 runs them all the same)"
      fi
    elif declare -F "$1_$part" > /dev/null; then
      "$1_$part"
    fi
  done
}

for part in $parts; do
  if ! declare -F "look_$part" > /dev/null && ! declare -F "build_$part" > /dev/null; then
    echo "there is no part '$part'; see the top of scripts/verify.sh" >&2
    exit 1
  fi
done

echo "$key" > "$logs/key.log"
say key "$key (SLANG_TEST_KEY=$key repeats the random programs and the order of tests)"
say machine "$(describe_machine)"
stage look
stage build
stage test
exit "$failed"
