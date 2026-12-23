# shellcheck shell=bash
# What scripts/format.sh and scripts/lint_files.sh share. Source it, do not run it.

# have <program> <what is left out without it>: whether a program is there. Without it the
# check is skipped and says so, but with STRICT=1 it fails: a check that nobody notices
# missing is worse than none.
have() {
  if command -v "$1" > /dev/null; then return 0; fi
  if [[ "${STRICT:-0}" == 1 ]]; then
    echo "MISSING $1, needed for $2: see 'mise install' and 'mise run doctor'"
    exit 2
  fi
  echo "skipped $2: $1 is missing"
  return 1
}

# sources <pattern...>: the files that git knows or could add, each ended by a zero byte
sources() {
  git ls-files -z --cached --others --exclude-standard --deduplicate -- "$@"
}
