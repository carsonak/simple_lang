#!/bin/bash
# Looks for mistakes in the C++ code with clang-tidy, by the rules in .clang-tidy.
# Run it with `mise run lint`, which has the right version.
#
# Usage: scripts/lint.sh [--all | files]
#   without any: the sources that differ from main, and those that include a header
#                that does
#   --all        every source
#   LINT_BASE=<rev>  what to compare with (default main); empty means --all
#   LINT_LIMIT=<n>   check at most this many, the changed ones first, and say how many are
#                left out (default: no limit)
#   CXX=<c++>    compiler whose options are used (default clang++-21)
#   JOBS=<n>     sources to check at once (default: all cores)
# Findings go to standard output, each once although many sources include a header.
# Exit status: 0 without findings, 1 with some, 2 when it could not run.
set -u
cd "$(dirname "$0")/.." || exit 2
export CXX="${CXX:-clang++-21}"
base="${LINT_BASE-main}"
logs="$PWD/build/lint-logs"

command -v clang-tidy > /dev/null || {
  echo "clang-tidy is missing: run 'mise install', then 'mise run lint'" >&2
  exit 2
}

# Sources that a changed file concerns: itself, or those that include it
concerned() {
  local file
  while read -r file; do
    case "$file" in
      *.cpp) echo "$file" ;;
      *.hpp | *.h) git grep -lE "#include \"([^\"]*/)?$(basename "$file")\"" -- '*.cpp' ;;
      *) ;; # not C++
    esac
  done
}

if [[ "${1:-}" == --all ]] || { [[ $# == 0 ]] && [[ -z "$base" ]]; }; then
  sources="$(git ls-files '*.cpp')"
elif [[ $# -gt 0 ]]; then
  sources="$(printf '%s\n' "$@" | concerned)"
else
  since="$(git merge-base HEAD "$base" 2> /dev/null)" || {
    echo "there is no '$base' to compare with; name files, or use --all" >&2
    exit 2
  }
  changed="$({
    git diff --name-only --diff-filter=d "$since"
    git ls-files --others --exclude-standard
  })"
  # Those that changed themselves first, then those that only include a changed header
  sources="$({
    grep '\.cpp$' <<< "$changed"
    grep -v '\.cpp$' <<< "$changed"
  } | concerned)"
fi
# Each once
sources="$(awk 'NF && !seen[$0]++' <<< "$sources")"
if [[ -n "${LINT_LIMIT:-}" && "$(wc -l <<< "$sources")" -gt "$LINT_LIMIT" ]]; then
  echo "skipped clang-tidy for $(($(wc -l <<< "$sources") - LINT_LIMIT)) of $(wc -l <<< "$sources") sources, over the limit of $LINT_LIMIT"
  sources="$(head -n "$LINT_LIMIT" <<< "$sources")"
fi
if [[ -z "$sources" ]]; then
  echo "no C++ source to check"
  exit 0
fi

rm -rf "$logs"
mkdir -p "$logs"
{ cmake --preset lint && cmake --build build/lint --target lib/diag/error_pages.inc; } \
  > "$logs/configure.log" 2>&1 || {
    tail -n 25 "$logs/configure.log" >&2
    exit 2
  }

# Several targets build the sources of the runtime, each with other options. One look at
# each source is enough, with the options of the first target.
commands="$PWD/build/lint/once"
mkdir -p "$commands"
python3 - build/lint/compile_commands.json "$commands/compile_commands.json" << 'EOF' || exit 2
import json, sys
once = {}
for entry in json.load(open(sys.argv[1])):
    once.setdefault(entry["file"], entry)
json.dump(list(once.values()), open(sys.argv[2], "w"))
EOF

# One log for each source; a source that no target builds has no options and is left out
# clang-tidy brings the headers of the compiler, but not those of the sanitizers
sanitizer_headers="$("$CXX" -print-resource-dir)/include"
export logs commands sanitizer_headers
xargs -P "${JOBS:-$(nproc)}" -I{} bash -c '
  file="$1"
  grep -qF "/$file\"" "$commands/compile_commands.json" || exit 0
  clang-tidy --quiet -p "$commands" --extra-arg=-idirafter "--extra-arg=$sanitizer_headers" "$file" > "$logs/${file//\//.}.txt" 2>&1 ||
    echo "$file" >> "$logs/failed"
' _ {} <<< "$sources"

findings="$logs/findings.txt"
# What the analyzer says about system headers is not about this code
cat "$logs"/*.cpp.txt | grep -E '(warning|error): ' | sed "s#$PWD/##" | grep -v '^/' |
  sort -u > "$findings"
if [[ -s "$findings" ]] || [[ -e "$logs/failed" ]]; then
  cat "$findings"
  echo "$(wc -l < "$findings") findings in $(wc -l <<< "$sources") sources; with their surroundings in $logs" >&2
  exit 1
fi
echo "$(wc -l <<< "$sources") sources without findings"
