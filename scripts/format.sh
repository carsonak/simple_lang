#!/bin/bash
# Formats the code, each kind of file with its own program and its own rules. Run it with
# `mise run format`, which has the right versions: others format differently.
#
# Usage: scripts/format.sh [--check] [files]
#   without files: every file that git knows
#   --check   change nothing, and tell what is not formatted
#   STRICT=1  a missing program is a failure, instead of skipping its files
#
# Files            Program       Rules
# C++              clang-format  .clang-format
# shell            shfmt         .editorconfig
# Python           ruff          ruff.toml; then scripts/blank_lines.py
# CMake            gersemi       .gersemirc
# TOML             taplo         .taplo.toml
# Go, Rust         gofmt, rustfmt; the benchmarks, with the rules of the language
# Exit status: 0 when done or nothing to change, 1 when --check found something or a file
# has errors, 2 when a program is missing.
set -u
cd "$(dirname "$0")/.." || exit 2
. scripts/tools.sh

check=""
if [[ "${1:-}" == --check ]]; then
  check=1
  shift
fi
named=("$@")
failed=0

# collect <pattern...>: sets `files` to the files to format that fit one of the patterns
collect() {
  files=()
  if [[ ${#named[@]} == 0 ]]; then
    mapfile -d '' -t files < <(sources "$@")
  else
    local file pattern
    for file in "${named[@]}"; do
      for pattern in "$@"; do
        # shellcheck disable=SC2053 # the pattern is one
        if [[ "$file" == $pattern ]]; then files+=("$file"); fi
      done
    done
  fi
  [[ ${#files[@]} -gt 0 ]]
}

# run <program and options...>: runs it on `files`, on several cores
run() {
  printf '%s\0' "${files[@]}" | xargs -0 -P "$(nproc)" -n 32 "$@" || failed=1
}

if collect '*.cpp' '*.hpp' '*.h' && have clang-format "the format of C++"; then
  if [[ -n "$check" ]]; then
    run clang-format --style=file --dry-run --Werror
  else
    run clang-format --style=file -i
  fi
fi

if collect '*.sh' && have shfmt "the format of shell scripts"; then
  if [[ -n "$check" ]]; then run shfmt --diff; else run shfmt --write; fi
fi

if collect '*.py' && have ruff "the format of Python"; then
  if [[ -n "$check" ]]; then
    run ruff format --quiet --diff
    run scripts/blank_lines.py --check
  else
    run ruff format --quiet
    run scripts/blank_lines.py
  fi
fi

if collect '*CMakeLists.txt' '*.cmake' && have gersemi "the format of CMake"; then
  if [[ -n "$check" ]]; then
    run gersemi --quiet --diff --check
  else
    run gersemi --quiet --in-place
  fi
fi

if collect '*.toml' && have taplo "the format of TOML"; then
  if [[ -n "$check" ]]; then
    RUST_LOG=warn run taplo format --check --diff
  else
    RUST_LOG=warn run taplo format
  fi
fi

if collect '*.go' && have gofmt "the format of Go"; then
  if [[ -n "$check" ]]; then
    # It lists what is not formatted, but calls that a success
    unformatted="$(gofmt -l "${files[@]}")" || failed=1
    if [[ -n "$unformatted" ]]; then
      printf 'not formatted: %s\n' "$unformatted"
      failed=1
    fi
  else
    run gofmt -w
  fi
fi

if collect '*.rs' && have rustfmt "the format of Rust"; then
  if [[ -n "$check" ]]; then
    run rustfmt --edition 2024 --check
  else
    run rustfmt --edition 2024
  fi
fi

exit "$failed"
