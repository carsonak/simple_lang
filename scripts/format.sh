#!/bin/bash
# Formats the C++ code with clang-format, by the rules in .clang-format.
# Run it with `mise run format`, which has the right version: others format differently.
#
# Usage: scripts/format.sh [--check] [files]
#   without files: every C++ file that git knows
#   --check   change nothing, and print what is not formatted
# Exit status: 0 when done or nothing to change, 1 when --check found something,
# 2 when it could not run.
set -u
cd "$(dirname "$0")/.." || exit 2

command -v clang-format > /dev/null || {
  echo "clang-format is missing: run 'mise install', then 'mise run format'" >&2
  exit 2
}
mode=(-i)
if [ "${1:-}" = --check ]; then
  mode=(--dry-run --Werror)
  shift
fi
if [ $# = 0 ]; then
  mapfile -t files < <(git ls-files --cached --others --exclude-standard \
    '*.cpp' '*.hpp' '*.h')
else
  files=("$@")
fi
printf '%s\0' "${files[@]}" |
  xargs -0 -P "$(nproc)" -n 32 clang-format --style=file "${mode[@]}" || exit 1
