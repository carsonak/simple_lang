#!/bin/bash
# Type-checks the sources of the runtime as code for a 32-bit system, without building it.
#
# Usage: scripts/check_32bit.sh
#   CXX=<clang++>  compiler (default clang++-21)
#   STRICT=1       missing 32-bit headers are a failure, instead of skipping the check
# Needs the 32-bit headers of the C and C++ libraries: the packages libc6-dev-i386 and
# lib32stdc++-15-dev on Ubuntu.
# Exit status: 0 without errors, 1 with some, 2 when it could not run.
#
# Also compares the places in coroutine_layout.h with the runtime's own structs for pointers of
# four bytes, which a 64-bit build cannot do. lib/bigint is left out: it needs 128-bit integers.
set -u
cd "$(dirname "$0")/.." || exit 2
compiler="${CXX:-clang++-21}"
flags=(-m32 -std=c++23 -fsyntax-only -Wall -Wextra -Werror -Iinclude -Ilib/runtime
  -Ilib/runtime/coro)
# The kernel's headers serve both widths, but only lie in the folder for 64 bits
flags+=(-idirafter "/usr/include/$(uname -m)-linux-gnu")

if ! "$compiler" "${flags[@]}" -include cstdint -include sys/epoll.h -x c++ - < /dev/null 2> /dev/null; then
  if [[ "${STRICT:-0}" == 1 ]]; then
    echo "MISSING libc6-dev-i386 or lib32stdc++-15-dev, needed to check the runtime for 32 bits"
    exit 2
  fi
  echo "skipped the runtime for 32 bits: libc6-dev-i386 or lib32stdc++-15-dev is missing"
  exit 0
fi

# xargs gives 123 when one of them failed
find lib/runtime -name '*.cpp' -print0 | sort -z |
  xargs -0 -n 1 -P "$(nproc)" "$compiler" "${flags[@]}" || exit 1
echo "$(find lib/runtime -name '*.cpp' | wc -l) sources of the runtime are valid for 32 bits"
