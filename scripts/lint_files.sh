#!/bin/bash
# Looks for mistakes in everything that is not C++; scripts/lint.sh does that for C++.
# Run it with `mise run lint:files`, which has the right versions of the programs.
#
# Usage: scripts/lint_files.sh [check...]
#   without any: all of these
#     shell       mistakes in shell scripts, with shellcheck
#     python      mistakes in Python scripts, with ruff
#     cmake       mistakes and wrong names in CMake files, with cmake-lint
#     scripts     the tests of the scripts themselves
#     workflow    the GitHub workflows, with actionlint, and that they leave out no part
#                 of scripts/verify.sh
#     data        JSON and TOML that cannot be read
#     go          mistakes in the Go side of the benchmarks, with go vet
#     whitespace  blanks at the end of lines, conflict markers, a missing last newline
#     modes       scripts that cannot be run, and other files that can
#     paths       folders of somebody's own computer
#     markdown    broken Markdown, with markdownlint
#   STRICT=1  a missing program is a failure, instead of skipping its check
# Exit status: 0 without findings, 1 with some, 2 when it could not run.
# shellcheck disable=SC2329 # the loop at the end calls each check_... by its name
set -u
cd "$(dirname "$0")/.." || exit 2
. scripts/tools.sh

check_shell() {
  have shellcheck "mistakes in shell scripts" || return 0
  sources '*.sh' | xargs -0 shellcheck
}

check_python() {
  have ruff "mistakes in Python" || return 0
  ruff check --quiet .
}

check_cmake() {
  have cmake-lint "mistakes in CMake files" || return 0
  sources '*CMakeLists.txt' '*.cmake' |
    xargs -0 cmake-lint -c cmake-format.json --suppress-decorations --
}

check_scripts() {
  local status=0
  python3 scripts/test_code_shape.py || status=1
  scripts/test_checks.sh || status=1
  return "$status"
}

check_workflow() {
  local list workflow parts part status=0
  # Each list of parts in verify.sh, and the workflow that goes through it. The instruction
  # counts belong to one processor, and GitHub's differ.
  for list in short:checks full:full; do
    workflow=".github/workflows/${list#*:}.yml"
    parts="$(sed -n "s/^${list%:*}_parts=\"\(.*\)\"$/\1/p" scripts/verify.sh)"
    if [[ -z "$parts" ]]; then
      echo "scripts/verify.sh: its list '${list%:*}_parts' was not found"
      status=1
    fi
    for part in $parts; do
      if [[ "$part" != counts ]] &&
        ! grep -qE "^ +(- )?parts: ([a-z -]+ )?$part( |$)" "$workflow"; then
        echo "$workflow: no job runs the part '$part' of scripts/verify.sh"
        status=1
      fi
    done
  done
  have actionlint "mistakes in the workflow" || return "$status"
  actionlint || status=1
  return "$status"
}

check_data() {
  local status=0
  sources '*.json' | python3 -c '
import json, sys
bad = 0
for name in filter(None, sys.stdin.read().split("\0")):
    try:
        with open(name, encoding="utf-8") as file:
            json.load(file)
    except ValueError as error:
        print(f"{name}: {error}")
        bad = 1
sys.exit(bad)' || status=1
  have taplo "mistakes in TOML" || return "$status"
  sources '*.toml' | RUST_LOG=warn xargs -0 taplo lint || status=1
  return "$status"
}

check_go() {
  have go "mistakes in Go" || return 0
  local file status=0
  # Each file is a program of its own
  while IFS= read -r -d '' file; do
    go vet "$file" || status=1
  done < <(sources '*.go')
  return "$status"
}

check_whitespace() {
  local status=0 empty file
  empty="$(git hash-object -t tree /dev/null)"
  # .gitattributes has the files that may have such lines
  git diff --check "$empty" || status=1
  while IFS= read -r file; do
    echo "$file: no newline at the end"
    status=1
  done < <(git grep -zlI '' -- . ':!*.out' ':!*.bin' ':!tests/fuzz/corpus' |
    xargs -0 -n 64 bash -c 'for f; do if [[ -s "$f" && -n "$(tail -c 1 "$f")" ]]; then
      echo "$f"; fi; done' _)
  return "$status"
}

check_modes() {
  local file status=0 shebang
  while IFS= read -r -d '' file; do
    shebang=""
    if [[ "$(head -c 2 "$file")" == '#!' ]]; then shebang=1; fi
    if [[ -x "$file" && -z "$shebang" ]]; then
      echo "$file: can be run, but does not say with what; chmod -x, or add a first line"
      status=1
    elif [[ ! -x "$file" && -n "$shebang" ]]; then
      echo "$file: says how to run it, but cannot be run; chmod +x"
      status=1
    fi
  done < <(sources '*.sh' '*.py' '*.cpp' '*.hpp' '*.md' '*.toml' '*.sl')
  return "$status"
}

check_paths() {
  # This line itself must not fit the pattern
  if git grep -nIE '(/home|/Users)/[a-z]|/mnt/[c]/' -- . ':!scripts/lint_files.sh'; then
    echo "folders of one computer mean nothing on another"
    return 1
  fi
}

check_markdown() {
  have markdownlint-cli2 "mistakes in Markdown" || return 0
  sources '*.md' | xargs -0 markdownlint-cli2 --no-globs 2>&1 | grep -vE '^(markdownlint-cli2|Finding|Linting|Summary: 0)'
  return "${PIPESTATUS[1]}"
}

all=(shell python cmake scripts workflow data go whitespace modes paths markdown)
if [[ $# -gt 0 ]]; then all=("$@"); fi
for name in "${all[@]}"; do
  if ! declare -F "check_$name" > /dev/null; then
    echo "there is no check '$name'; see the top of scripts/lint_files.sh" >&2
    exit 2
  fi
done

failed=0
for name in "${all[@]}"; do
  if "check_$name"; then
    echo "ok $name"
  else
    echo "FAILED $name"
    failed=1
  fi
done
exit "$failed"
