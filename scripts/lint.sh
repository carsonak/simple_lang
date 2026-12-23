#!/bin/bash
# Looks for mistakes in the C++ code with clang-tidy, by the rules in .clang-tidy.
# Run it with `mise run lint`, which has the right version.
#
# Usage: scripts/lint.sh [--all | files]
#   without any: the sources that differ from main, and for each changed header one source that
#                includes it, since a header is only checked together with one
#   --all        every source
#   CHANGED_SINCE=<rev>  what to compare with (default main); empty means --all
#   LINT_INCLUDERS=1     every source that includes a changed header, instead of one
#   CXX=<c++>    compiler whose options are used (default clang++-21)
#   JOBS=<n>     sources to check at once (default: all cores)
#   CTCACHE_DISABLE=1    look at every source again. Otherwise ctcache, if it is there, remembers
#                what clang-tidy said: https://github.com/matus-chochlik/ctcache
# Findings go to standard output, each once although many sources include a header, and so do the
# names of sources that clang-tidy could not compile, since it did not check those.
# Exit status: 0 without findings, 1 with some, 2 when it could not run.
set -u
cd "$(dirname "$0")/.." || exit 2
export CXX="${CXX:-clang++-21}"
base="${CHANGED_SINCE-main}"
logs="$PWD/build/lint-logs"

command -v clang-tidy > /dev/null || {
  echo "clang-tidy is missing: run 'mise install', then 'mise run lint'" >&2
  exit 2
}

# includers <header>: the sources that include it, the one named like it first
includers() {
  local name
  name="$(basename "$1")"
  git ls-files "*/${name%.*}.cpp"
  git grep -lE "#include \"([^\"]*/)?$name\"" -- '*.cpp'
}

# Reads names of files, and prints the sources to look at for them
concerned() {
  local file header found=() headers=()
  while read -r file; do
    case "$file" in
      *.cpp) found+=("$file") ;;
      *.hpp | *.h) headers+=("$file") ;;
      *) ;; # not C++
    esac
  done
  for header in "${headers[@]}"; do
    if [[ -n "${LINT_INCLUDERS:-}" ]]; then
      mapfile -t -O "${#found[@]}" found < <(includers "$header")
    else
      mapfile -t -O "${#found[@]}" found < <(includers "$header" | head -n 1)
    fi
  done
  printf '%s\n' "${found[@]}"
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
  sources="$({
    git diff --name-only --diff-filter=d "$since"
    git ls-files --others --exclude-standard
  } | concerned)"
fi
sources="$(sort -u <<< "$sources" | grep -v '^$')"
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

# ctcache takes no notice of the version of clang-tidy, so each version gets a directory. Comments
# matter because of NOLINT. What it stores holds full paths, and so does what it compares:
# checkouts in different directories share nothing.
version="$(clang-tidy --version | grep -oE '[0-9]+(\.[0-9]+)+' | head -n 1)"
export CTCACHE_DIR="${CTCACHE_DIR:-${XDG_CACHE_HOME:-$HOME/.cache}/simple_lang/lint}/$version"
export CTCACHE_SAVE_OUTPUT=1 CTCACHE_HASH_INCLUDED_FILES=1 CTCACHE_NO_LOCAL_STATS=1

# One log for each source; one that no target builds has no options and is only named. A source
# that fails is looked at again: a crash may have been remembered, or a missing header.
# clang-tidy brings the headers of the compiler, but not those of the sanitizers.
sanitizer_headers="$("$CXX" -print-resource-dir)/include"
export logs commands sanitizer_headers
xargs -P "${JOBS:-$(nproc)}" -I{} bash -c '
  file="$1"
  grep -qF "/$file\"" "$commands/compile_commands.json" || {
    echo "$file" >> "$logs/unbuilt"
    exit 0
  }
  tidy=("$(command -v clang-tidy)" --quiet -p "$commands" --extra-arg=-idirafter
    "--extra-arg=$sanitizer_headers" "$PWD/$file")
  log="$logs/${file//\//.}.txt"
  if command -v clang-tidy-cache > /dev/null; then
    clang-tidy-cache "${tidy[@]}" > "$log" 2>&1 && exit
  fi
  "${tidy[@]}" > "$log" 2>&1 || echo "$file" >> "$logs/failed"
' _ {} <<< "$sources"

findings="$logs/findings.txt"
# What the analyzer says about headers of the system, or of libraries fetched into the
# build directory, is not about this code
cat "$logs"/*.cpp.txt | grep -E '(warning|error): ' | sed "s#$PWD/##" | grep -vE '^(/|build/)' |
  sort -u > "$findings"

# clang-tidy only fails for a source that does not compile, or when it crashes. The compiler
# often notices that inside a header of the system, which is not among the findings.
if [[ -e "$logs/failed" ]]; then
  while read -r file; do
    log="$logs/${file//\//.}.txt"
    reason="$(grep -m 1 -oE 'error: .*' "$log")" || reason="error: $(tail -n 1 "$log")"
    echo "$file: not checked, since it does not compile: ${reason#error: }"
  done < <(sort "$logs/failed") >> "$findings"
fi
if [[ -e "$logs/unbuilt" ]]; then
  echo "not checked, since no target builds them: $(sort "$logs/unbuilt" | tr '\n' ' ')" >&2
fi
if [[ -s "$findings" ]]; then
  cat "$findings"
  echo "$(wc -l < "$findings") findings in $(wc -l <<< "$sources") sources; with their surroundings in $logs" >&2
  exit 1
fi
echo "$(wc -l <<< "$sources") sources without findings"
