#!/bin/bash
# Searches for inputs that the compiler handles wrongly. Run it with
# `mise run fuzz <programs|references|rejected|frontend> [seconds]`.
#
# The inputs found so far stay in build/fuzz/found, so that the next run goes on
# from there; those that fail are in build/fuzz/failed.
# Exit status: 0 when nothing was wrong.
set -eu
cd "$(dirname "$0")/.."
target="$1"
seconds="${2:-300}"
CXX="${CXX:-clang++-21}" cmake --preset fuzz > /dev/null
cmake --build --preset fuzz --target "fuzz_$target"

# Most of the time goes into the compilers that the fuzzer starts
case "$target" in
  programs | references)
    CXX="${CXX:-clang++-21}" cmake --preset release > /dev/null
    cmake --build --preset release --target slangc
    export SLANG_FUZZ_FAST_SLANGC="$PWD/release/tools/slangc/slangc"
    ;;
  *) ;; # these start none
esac

found="build/fuzz/found/$target"
mkdir -p "$found" build/fuzz/failed
case "$target" in
  # Programs need many bytes, one for each decision
  programs | rejected) options=(-max_len=4096 -len_control=0 "$found") ;;
  # Most tries write no statement, since the compiler rejects them
  references) options=(-max_len=16384 -len_control=0 "$found") ;;
  frontend)
    seeds=build/fuzz/seeds
    mkdir -p "$seeds"
    n=0
    while read -r file; do
      n=$((n + 1))
      cp "$file" "$seeds/$n.sl"
    done < <(find tests/lang tests/fuzz/corpus/frontend std -name '*.sl' | sort)
    options=(-max_len=6000 "$found" "$seeds")
    ;;
  *)
    echo "usage: scripts/fuzz.sh programs|references|rejected|frontend [seconds]" >&2; exit 2
    ;;
esac
# The limits make an input that takes memory or time without end a failure
exec "build/fuzz/tests/fuzz/fuzz_$target" -max_total_time="$seconds" \
  -rss_limit_mb=1400 -malloc_limit_mb=700 -timeout=60 -print_final_stats=1 \
  -artifact_prefix=build/fuzz/failed/ "${options[@]}"
