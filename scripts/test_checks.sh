#!/bin/bash
# Tests scripts/format.sh, scripts/lint_files.sh and scripts/lint.sh: each check has to accept a
# small repository without mistakes, and to fail for one mistake of its kind. Also tests in which
# order scripts/verify.sh builds and tests.
# `mise run lint:files` runs it. Exit status: 0 when every check does so.
# shellcheck disable=SC2329 # start() calls the functions that seem unused
set -u
root="$(cd "$(dirname "$0")/.." && pwd)" || exit 2
all="$(mktemp -d)" || exit 2
trap 'rm -rf "$all"' EXIT
started=0

# start <function> [argument...]: runs a group of tests beside the others, as many at a time as there
# are processors. Each group has a directory of its own, $work, and sets $wrong to 1 for a mistake.
start() {
  while (("$(jobs -rp | wc -l)" >= ${JOBS:-$(nproc)})); do wait -n; done
  started=$((started + 1))
  (
    work="$all/$started" wrong=0
    "$@"
    # A group that ends early leaves no such file, and so counts as a mistake too
    if [[ "$wrong" == 0 ]]; then touch "$all/$started.good"; fi
  ) > "$all/$started.log" 2>&1 &
}

# fresh: goes to a new repository with the scripts, their rules, and one good file of each kind
fresh() {
  rm -rf "$work/repo"
  mkdir -p "$work"/repo/{scripts,cmake,lib,tests,docs/diagrams,docs/images,.github/workflows}
  cd "$work/repo" || exit 2
  cp "$root"/scripts/{format.sh,lint_files.sh,lint.sh,verify.sh,tools.sh,blank_lines.py} scripts/
  cp -R "$root/scripts/diagrams" scripts/
  cp "$root/docs/diagrams/move.toml" docs/diagrams/
  cp "$root/docs/images/move.svg" docs/images/
  cp "$root"/{.clang-format,.editorconfig,.gersemirc,.gitattributes} .
  cp "$root"/{.markdownlint-cli2.yaml,.shellcheckrc,.taplo.toml,ruff.toml} .
  cp "$root/.github/actionlint.yaml" .github/
  cp "$root"/.github/workflows/*.yml .github/workflows/
  printf 'int one() {\n  return 1;\n}\n' > a.cpp
  printf '"""Nothing."""\n' > a.py
  printf 'set(size 1)\n' > a.cmake
  printf 'a = 1\n' > a.toml
  printf '{ "a": 1 }\n' > a.json
  printf 'package main\n\nfunc main() {}\n' > a.go
  printf 'fn main() {}\n' > a.rs
  printf '# Title\n\nText.\n' > a.md
  git init -q . && git add -A
}

# expect <0|1> <what> <command...>: runs a script of this repository, which has to end so
expect() {
  local status=0 want="$1" what="$2" output
  shift 2
  git add -A
  output="$("$@" 2>&1)" || status=$?
  if [[ "$status" != "$want" ]]; then
    printf 'test_checks.sh: %s: ended with %s instead of %s\n%s\n' "$what" "$status" "$want" "$output"
    wrong=1
  fi
}

# finds <check> <program it needs, or -> <what> <file> <text>: the check has to fail for a
# file with this text
finds() {
  if [[ "$2" != - ]] && ! command -v "$2" > /dev/null; then
    echo "skipped the test of '$1': $2 is missing"
    return
  fi
  fresh
  printf '%b' "$5" > "$4"
  if [[ "$1" == format ]]; then
    expect 1 "$3" scripts/format.sh --check
    # Formatting has to repair what the check complains about
    expect 0 "formatting $4" scripts/format.sh
    expect 0 "$4 once formatted" scripts/format.sh --check
  else
    expect 1 "$3" scripts/lint_files.sh "$1"
  fi
}

good_files() {
  fresh
  expect 0 "good files, format" scripts/format.sh --check
  # Not `scripts`, which would run this test again
  expect 0 "good files" scripts/lint_files.sh shell python workflow data go whitespace modes \
    paths markdown diagrams
}
start good_files

start finds format clang-format "unformatted C++" a.cpp 'int  one( ){return 1;}\n'
start finds format shfmt "an unformatted shell script" a.sh 'if true\nthen echo a\nfi\n'
start finds format ruff "unformatted Python" a.py "a = 'b'\n"
start finds format ruff "a block without a blank line after it" a.py 'if 1:\n    pass\nprint()\n'
start finds format gersemi "unformatted CMake" a.cmake 'set( size   1 )\n'
start finds format taplo "unformatted TOML" a.toml 'a=1\n'
start finds format gofmt "unformatted Go" a.go 'package main\nfunc main() { }\n'
start finds format rustfmt "unformatted Rust" a.rs 'fn main( ) { }\n'

# shellcheck disable=SC2016 # the text of a script, not a variable
start finds shell shellcheck "an unquoted variable" a.sh '#!/bin/bash\na="$1"\nrm $a\n'
start finds python ruff "an unused import" a.py '"""Nothing."""\n\nimport os\n'
start finds data - "broken JSON" a.json '{ "a": 1, }\n'
start finds data taplo "broken TOML" a.toml 'a = \n'
start finds go go "a wrong format in Go" a.go \
  'package main\n\nimport "fmt"\n\nfunc main() { fmt.Printf("%d", "a") }\n'
start finds whitespace - "a blank at the end of a line" a.md '# Title \n'
start finds whitespace - "a conflict marker" a.py '<<<<<<< HEAD\n'
start finds whitespace - "a missing last newline" a.md '# Title'
start finds modes - "a script that cannot be run" b.py '#!/usr/bin/env python3\n'
start finds paths - "a folder of one computer" a.md "See /ho""me/somebody/file.\n"
start finds markdown markdownlint-cli2 "a list without a blank line" a.md '# Title\n\nText:\n- one\n'
start finds workflow actionlint "a wrong key in the workflow" .github/workflows/b.yml 'nam: B\n'

start finds diagrams - "a picture without a description" docs/images/b.svg '<svg/>\n'
start finds diagrams - "a description of an unknown kind" docs/diagrams/b.toml 'kind = "b"\n'

old_picture() {
  fresh
  sed -i 's/EMPTY/GONE/' docs/diagrams/move.toml
  expect 1 "a picture that does not fit its description" scripts/lint_files.sh diagrams
  expect 0 "drawing it again" python3 scripts/diagrams
  expect 0 "the picture once drawn again" scripts/lint_files.sh diagrams
}
start old_picture

parts_without_a_job() {
  fresh
  sed -i 's/style files docs/style files/' .github/workflows/checks.yml
  expect 1 "a short part that no job runs" scripts/lint_files.sh workflow
  fresh
  sed -i 's/timing programs/timing/' .github/workflows/full.yml
  expect 1 "a part that no job of the full checks runs" scripts/lint_files.sh workflow
}
start parts_without_a_job

missing_programs() {
  fresh
  expect 2 "a check that does not exist" scripts/lint_files.sh nothing
  # Bash, git and the like, but none of the programs that mise brings
  expect 0 "a missing program" env PATH=/usr/bin:/bin STRICT=0 scripts/lint_files.sh markdown
  expect 2 "a missing program with STRICT" env PATH=/usr/bin:/bin STRICT=1 \
    scripts/lint_files.sh markdown
}
start missing_programs

# stand_ins <what clang-tidy says> <its exit status>: puts programs in place of CMake, clang-tidy
# and the compiler into the repository. build/looks gets a line each time that clang-tidy looks at
# a source.
stand_ins() {
  local name
  mkdir -p programs build/lint
  touch a.hpp
  printf '[{ "file": "%s/a.cpp", "command": "c++ -c %s/a.cpp" }]\n' "$PWD" "$PWD" \
    > build/lint/compile_commands.json
  {
    printf 'if [[ "$*" == *--version* ]]; then echo "version 1.0"; exit; fi\n'
    printf 'if [[ "$*" == *--dump-config* ]]; then cat .clang-tidy; exit; fi\n'
  } > programs/clang-tidy
  printf 'echo "$*" >> "%s/build/looks"\nprintf "%%b" "%s"\nexit %s\n' "$PWD" "$1" "$2" \
    >> programs/clang-tidy
  # Asked for the text after preprocessing, it names the files that it has read
  printf 'if [[ "$*" == *-E* ]]; then printf "# 1 \\"%%s\\"\\n" "%s/a.cpp" "%s/a.hpp"; fi\n' \
    "$PWD" "$PWD" > programs/c++
  printf 'true\n' > programs/cmake
  for name in clang-tidy c++ cmake; do
    sed -i '1i #!/bin/bash' "programs/$name"
    chmod +x "programs/$name"
  done
}

# lint <0|1> <what> <what it has to say> <what clang-tidy says> <its exit status>: runs
# scripts/lint.sh for a.cpp, with programs in place of CMake and clang-tidy, since what is
# tested is what becomes of clang-tidy's answer
lint() {
  local output status=0
  fresh
  stand_ins "$4" "$5"
  output="$(PATH="$PWD/programs:$PATH" CXX=true CTCACHE_DISABLE=1 scripts/lint.sh a.cpp 2>&1)" ||
    status=$?
  if [[ "$status" != "$1" ]] || [[ "$output" != *"$3"* ]]; then
    printf 'test_checks.sh: lint.sh, %s: ended with %s\n%s\n' "$2" "$status" "$output"
    wrong=1
  fi
}

start lint 0 "no finding" "1 sources without findings" '' 0
start lint 1 "a finding" "a.cpp:1:1: warning: bad" 'a.cpp:1:1: warning: bad [a-check]\n' 0
start lint 0 "a finding in a header of the system" "without findings" '/usr/a.h:1:1: warning: bad [b]\n' 0
start lint 1 "a source that does not compile, noticed in a header of the system" \
  "a.cpp: not checked, since it does not compile: incomplete type" \
  '/usr/a.h:1:1: error: incomplete type [clang-diagnostic-error]\n' 1
start lint 1 "a clang-tidy that crashes" "a.cpp: not checked" 'Stack dump\n' 139

# again <expected number of looks> <what>: runs lint.sh once more on the same files, and expects
# that clang-tidy has looked at a source so often by now, counted since the last new directory
again() {
  local looks
  PATH="$PWD/programs:$PATH" CXX=true CTCACHE_DIR="$PWD/build/answers" \
    scripts/lint.sh a.cpp > build/output 2>&1
  looks="$(wc -l < build/looks)"
  if [[ "$looks" != "$1" ]] || ! grep -q "a.cpp:1:1: warning: bad" build/output; then
    printf 'test_checks.sh: lint.sh, %s: %s looks instead of %s\n' "$2" "$looks" "$1"
    cat build/output
    wrong=1
  fi
}

# Only what lint.sh adds to ctcache or asks of it: comments, versions, and failures
kept_answers() {
  fresh
  echo "Checks: ''" > .clang-tidy
  stand_ins 'a.cpp:1:1: warning: bad [a-check]\n' 0
  again 1 "the first time"
  again 1 "nothing has changed"
  echo "// NOLINT" >> a.hpp
  again 2 "a comment in a header has changed"
  sed -i 's/c++ -c/c++ -O2 -c/' build/lint/compile_commands.json
  again 3 "the options have changed"
  echo "Checks: '*'" > .clang-tidy
  again 4 "the rules have changed"
  sed -i 's/version 1.0/version 2.0/' programs/clang-tidy
  again 5 "clang-tidy has changed"
  stand_ins 'a.cpp:1:1: warning: bad [a-check]\n/usr/a.h:1:1: error: worse\n' 1
  echo "// more" >> a.cpp
  again 7 "a source that fails, first with the cache and then without"
  again 8 "a source that still fails"
}
if command -v clang-tidy-cache > /dev/null; then
  start kept_answers
else
  echo "skipped the tests of the answers that lint.sh keeps: clang-tidy-cache is missing"
fi

# stages <0|1> <what> <pattern of the call that fails, or -> [NAME=value...]: runs the debug, timing,
# gcc and release parts of scripts/verify.sh, with programs in place of CMake and CTest that note
# how they were called in build/calls
stages() {
  local want="$1" what="$2" fails="$3" status=0 name
  shift 3
  mkdir -p programs build
  for name in cmake ctest g++-15; do
    # shellcheck disable=SC2016 # the text of a script, not a variable
    printf '#!/bin/bash\necho "%s ${SLANG_TEST_KEY:-} $*" >> "%s/build/calls"\n' \
      "$name" "$PWD" > "programs/$name"
    printf '[[ "%s $*" != %s ]]\n' "$name" "$fails" >> "programs/$name"
    chmod +x "programs/$name"
  done
  : > build/calls
  # Without the settings of the run that this test may be a part of
  env -u SLANG_TEST_KEY -u QUICK -u KEEP_GOING -u STRICT PATH="$PWD/programs:$PATH" \
    PARTS="debug timing gcc release" "$@" scripts/verify.sh -j 1 > build/output 2>&1 || status=$?
  if [[ "$status" != "$want" ]]; then
    printf 'test_checks.sh: verify.sh, %s: ended with %s instead of %s\n' "$what" "$status" "$want"
    cat build/output
    wrong=1
  fi
}

# called <what> <text>: the calls that stages() has noted, one letter for each, have to be these:
# b a build, t tests, r tests that are repeated
called() {
  local calls
  calls="$(sed -nE 's/^cmake .*--build.*/b/p; s/^ctest .*-L .*/r/p; s/^ctest .*/t/p' build/calls |
    tr -d '\n')"
  if [[ "$calls" != "$2" ]]; then
    printf 'test_checks.sh: verify.sh, %s: it called %s instead of %s\n' "$1" "$calls" "$2"
    cat build/calls
    wrong=1
  fi
}

order_and_key() {
  fresh
  stages 0 "nothing fails" -
  called "every build comes before the tests" bbbtrrtt
  if [[ "$(grep '^ctest' build/calls | grep -- '-L\|preset debug' | cut -d' ' -f2 | sort -u | wc -l)" != 1 ]]; then
    echo "test_checks.sh: verify.sh: a repeated test did not get the same key"
    wrong=1
  fi
  first="$(grep '^ctest' build/calls)"
  stages 0 "a second run" -
  if [[ "$(grep '^ctest' build/calls)" == "$first" ]]; then
    echo "test_checks.sh: verify.sh: two runs had the same key"
    wrong=1
  fi
  stages 0 "the key of an earlier run" - SLANG_TEST_KEY="$(head -n 1 <<< "$first" | cut -d' ' -f2)"
  if [[ "$(grep '^ctest' build/calls)" != "$first" ]]; then
    echo "test_checks.sh: verify.sh: the key of an earlier run did not repeat it"
    wrong=1
  fi
  stages 0 "without repeats" - QUICK=1
  called "without repeats" bbbttt
}
start order_and_key

failures() {
  fresh
  stages 1 "a build that fails" '"cmake --build --preset debug"*'
  called "a build that fails hides no other, and no test runs" bbb
  stages 1 "a build that fails, and KEEP_GOING" '"cmake --build --preset debug"*' KEEP_GOING=1
  called "tests of the build that failed do not run" bbbtt
  stages 1 "a test that fails" '"ctest --preset debug"*'
  called "no other tests after a failure" bbbt
  expect 1 "a part that does not exist" env PARTS=nothing scripts/verify.sh
}
start failures

wait
wrong=0
for ((group = 1; group <= started; group++)); do
  cat "$all/$group.log"
  if [[ ! -e "$all/$group.good" ]]; then
    wrong=1
    [[ -s "$all/$group.log" ]] || echo "test_checks.sh: group $group ended early and said nothing"
  fi
done
if [[ "$wrong" == 0 ]]; then echo "test_checks.sh: every check finds its mistake"; fi
exit "$wrong"
