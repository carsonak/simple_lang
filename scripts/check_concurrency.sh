#!/bin/bash
# The quick check for changes to coroutines: the scheduler in the simulator, and the
# programs of tests/lang/coroutines with their matrix of settings, with
# AddressSanitizer, and with ThreadSanitizer. Run it with `mise run test:concurrency`.
#
# Usage: scripts/check_concurrency.sh [programs or directories]
#   without any: tests/lang/coroutines
#   CXX=<c++>   compiler of the debug preset (default clang++-21)
#   JOBS=<n>    cores to use (default: all that this process may use)
# Each part prints one line with its time when it ends, and the end of its log when it
# failed. Logs go to build/concurrency.
# Exit status: 0 when every part passed, 1 otherwise.
set -u
cd "$(dirname "$0")/.." || exit 1
logs="$PWD/build/concurrency"
mkdir -p "$logs"
rm -f "$logs"/*.log
export CXX="${CXX:-clang++-21}"
# The compiled std that the tests share, instead of the user's cache
export SLANG_CACHE_DIR="${SLANG_CACHE_DIR:-$PWD/debug/test-cache}"
cores="${JOBS:-$(nproc)}"
programs=("$@")
if [[ $# == 0 ]]; then programs=(tests/lang/coroutines); fi
lang_tests=debug/tests/lang/slang_lang_tests

say() { printf '%-8s %6s  %s\n' "$1" "$2" "$3"; }

# part <name> <log> <command...>: runs a command, keeps its output in a log, and
# prints how it ended and how long it took
part() {
  local name="$1" log="$logs/$2.log" start=$EPOCHREALTIME status=0 time
  shift 2
  "$@" > "$log" 2>&1 || status=$?
  time="$(awk -v a="$start" -v b="$EPOCHREALTIME" 'BEGIN { printf "%.1fs", b - a }')"
  if [[ "$status" == 0 ]]; then
    say ok "$time" "$name"
  else
    # One text, so that parts that end together do not mix their lines
    say FAILED "$time" "$name, see $log
$(tail -n 25 "$log")"
    return 1
  fi
}

# Tells whether the debug preset has a target
has_target() { cmake --build --preset debug --target help | grep -q "^$1:"; }

# shellcheck disable=SC2329 # `part build` calls it
build() {
  cmake --build --preset debug --parallel "$cores" --target "$@"
}

part configure configure cmake --preset debug || exit 1
targets=(slangc slang_lang_tests)
simulator="" fibers=""
if has_target test_concurrency; then
  targets+=(test_concurrency)
  simulator=1
fi
if has_target test_race; then
  targets+=(test_race)
  fibers=1
fi
part build build build "${targets[@]}" || exit 1

failed=0

# The short parts run side by side and share the cores. With fewer cores than parts,
# as many parts as there are cores run at a time.
# The second look at races shows ThreadSanitizer what the scheduler does itself.
short=(asan race race-runtime)
if [[ -n "$simulator" ]]; then
  short=(simulator "${short[@]}")
else
  say skipped - "simulator: this checkout has no test_concurrency yet"
fi
if [[ -n "$fibers" ]]; then short+=(fibers); fi
lanes=$((cores < ${#short[@]} ? cores : ${#short[@]}))
share=$((cores / lanes))

run_short() {
  case "$1" in
    simulator)
      part "simulator" simulator \
        "$(find debug/tests -name test_concurrency -type f | head -n 1)"
      ;;
    fibers)
      part "races between tasks" fibers \
        "$(find debug/tests -name test_race -type f | head -n 1)"
      ;;
    race-runtime)
      SLANG_RACE_RUNTIME=1 part "programs --race, runtime too" race-runtime \
        "$lang_tests" -j"$share" --race "${programs[@]}"
      ;;
    *) part "programs --$1" "$1" "$lang_tests" -j"$share" "--$1" "${programs[@]}" ;;
  esac
}

running=0
for name in "${short[@]}"; do
  if [[ "$running" -ge "$lanes" ]]; then
    wait -n || failed=1
    running=$((running - 1))
  fi
  run_short "$name" &
  running=$((running + 1))
done
while [[ "$running" -gt 0 ]]; do
  wait -n || failed=1
  running=$((running - 1))
done

# The matrix has more to do than all others together. After them it can use every core,
# which takes less time than keeping one of them for each part until the end.
part "programs, all settings" matrix "$lang_tests" -j"$cores" "${programs[@]}" || failed=1
exit "$failed"
