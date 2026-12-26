#!/usr/bin/env python3
"""Finds the tests that a change concerns: those whose program is compiled again for it.

Changed files lead to each source that includes them, however indirectly, and from there to
each program that contains one of these sources. Programs and documents that a test reads
while it runs are looked at too. What this cannot see is code that relies on something which a
change breaks elsewhere, without being compiled again; the full checks run every test.

    affected_tests.py targets <share> <build folder> <revision>   the programs to build
    affected_tests.py tests <share> <build folder> <revision>     the names of the tests, once built

Changes are counted from where HEAD left the revision, together with those not committed.
Everything counts as changed when the revision is empty.

Two machines can share the work. `language` is what compiles programs in the language: tests/lang,
the examples in documents, and std. `parts` is the rest, mostly the tests of the C++ code.
"""

from __future__ import annotations

import json
import re
import subprocess
import sys
from collections.abc import Iterable, Mapping
from pathlib import Path, PurePosixPath

INCLUDE = re.compile(r'^\s*#\s*include\s+"([^"]+)"', re.M)
CODE = (".cpp", ".hpp", ".h", ".def", ".inc")
# These change how everything is built or which tests run
EVERYTHING = re.compile(
    r"(.*/)?CMakeLists\.txt|CMakePresets\.json|cmake/.*|lib/pch/.*"
    r"|scripts/(verify\.sh|tools\.sh|affected_tests\.py)"
)
# The programs that make up the share `language`
LANGUAGE = ("slang_lang_tests", "slangc")
# No test reads these
NOTHING = re.compile(
    r"scripts/.*|\.[^/]*|\.github/.*|mise\.toml|ruff\.toml|Doxyfile|LICENSE"
    r"|benchmarks/.*\.(py|go|rs|md|toml|lock)|benchmarks/kernels/baseline\.json"
)

# Programs that read files of the project while they run, which no include shows
READERS = (
    (re.compile(r"(include|lib|tools)/.*\.(cpp|hpp|h)"), "test_portability"),
    (
        re.compile(r"include/slang/runtime/.*|tests/lang/.*|docs/reference/systems\.md"),
        "test_targets",
    ),
    (re.compile(r"docs/simple_lang(_lexer)?\.g4"), "test_lexer"),
    (re.compile(r"lib/runtime/coro/.*"), "test_runtime"),
)


def compiled_again(changed: Iterable[str], sources: Mapping[str, str]) -> set[str]:
    """Adds to the changed files all those that include them.

    An include counts for every file whose path ends in it. That is sometimes one too many,
    but never one too few.
    """
    by_name: dict[str, list[str]] = {}
    for path in sources:
        by_name.setdefault(PurePosixPath(path).name, []).append(path)

    users: dict[str, set[str]] = {}
    for path, text in sources.items():
        for written in INCLUDE.findall(text):
            include = written.removeprefix("./")
            while include.startswith("../"):
                include = include[3:]

            for target in by_name.get(PurePosixPath(include).name, ()):
                if f"/{target}".endswith(f"/{include}"):
                    users.setdefault(target, set()).add(path)

    found = set(changed)
    waiting = list(found)
    while waiting:
        for user in users.get(waiting.pop(), ()):
            if user not in found:
                found.add(user)
                waiting.append(user)

    return found


class Selection:
    """What a set of changed files concerns."""

    def __init__(self, changed: Iterable[str], sources: Mapping[str, str]) -> None:
        """Sorts the changed files by the kind of test that notices them."""
        self.everything = False
        self.library = False
        self.names: list[str] = []
        self.readers: set[str] = set()
        code = []
        for path in changed:
            self.readers.update(program for files, program in READERS if files.fullmatch(path))
            if EVERYTHING.fullmatch(path):
                self.everything = True
            elif path.startswith("tests/grammar/"):
                self.names.append(r"docs\.grammar")
            elif path.startswith("std/"):
                self.library = True
                self.names.append(r"docs\.grammar")
            elif match := re.fullmatch(r"tests/lang/([^/]+)/.+", path):
                # Its C++ code is in tests/lang/runner; `x.cpp` elsewhere would be data
                if match[1] == "runner":
                    code.append(path)
                else:
                    self.names += [
                        rf"lang\.{re.escape(match[1])}",
                        "Every code and rule .*",
                        r"docs\.grammar",
                    ]
            elif re.fullmatch(r"docs/.*|README\.md", path):
                self.names += [r"docs\.examples\..*", "Every code and rule .*", r"docs\.grammar"]
                # The pages of the errors are part of the compiler
                code.append(path)
            elif path.startswith("benchmarks/kernels/slang/"):
                self.names += [r"bench_.*", r"docs\.grammar"]
            elif path.endswith(CODE):
                code.append(path)
            elif not NOTHING.fullmatch(path):
                self.everything = True

        self.files = compiled_again(code, sources)

    def concerns_program(self, name: str, inputs: Iterable[str]) -> bool:
        """Whether a program made from these files has to be tested again."""
        return (
            self.everything
            or PurePosixPath(name).name in self.readers
            or not self.files.isdisjoint(inputs)
            # std is compiled by whatever contains the semantic analysis
            or (self.library and any(path.startswith("lib/sema/") for path in inputs))
        )

    def concerns_test(self, name: str) -> bool:
        """Whether a test reads something that has changed."""
        return any(re.fullmatch(pattern, name) for pattern in self.names)


def belongs_to(share: str, program: str) -> bool:
    """Whether a program, or a test that starts it, is in this share of the work."""
    return share == "all" or (share == "language") == (PurePosixPath(program).name in LANGUAGE)


def output_of(*command: str, folder: Path | None = None) -> str:
    """Runs a program and gives what it prints."""
    return subprocess.run(command, cwd=folder, check=True, capture_output=True, text=True).stdout


def changed_files(revision: str) -> list[str]:
    """Lists what differs from where HEAD left the revision, new files included."""
    base = output_of("git", "merge-base", "HEAD", revision).strip()
    # Both names of a file that was moved
    changed = output_of("git", "diff", "--name-only", "--no-renames", "-z", base)
    new = output_of("git", "ls-files", "--others", "--exclude-standard", "-z")
    return [path for path in (changed + new).split("\0") if path]


def programs(build: Path) -> dict[str, set[str]]:
    """Gives the files that each executable is made from, and those of programs it starts."""
    root = Path.cwd()
    made: dict[str, set[str]] = {}
    for line in output_of("ninja", "-t", "targets", "all", folder=build).splitlines():
        target, _, rule = line.partition(": ")
        # The same step also writes the list of tests in it
        if rule.startswith("CXX_EXECUTABLE_LINKER") and not target.endswith(".cmake"):
            made[target] = set()

    for target, inputs in made.items():
        for line in output_of("ninja", "-t", "inputs", target, folder=build).splitlines():
            path = Path(line)
            if path.is_absolute() and path.is_relative_to(root):
                inputs.add(path.relative_to(root).as_posix())

    return made


def tests(build: Path) -> list[tuple[str, str]]:
    """Lists each test with the executable that it starts, as Ninja names it."""
    return tests_in(json.loads(output_of("ctest", "--show-only=json-v1", folder=build)), build)


def tests_in(listing: dict, build: Path) -> list[tuple[str, str]]:
    """Lists the tests in what CTest tells about them.

    A test whose executable has not been built has no command. It is left out: the other share
    builds and runs it.
    """
    found = []
    for test in listing["tests"]:
        if "command" not in test:
            continue

        started = [Path(word) for word in test["command"] if word.startswith("/")]
        names = [p.relative_to(build).as_posix() for p in started if p.is_relative_to(build)]
        found.append((test["name"], names[0] if names else ""))

    return found


def main(arguments: list[str]) -> int:
    """Prints targets or tests, one on each line."""
    if (
        len(arguments) != 4
        or arguments[0] not in ("targets", "tests")
        or arguments[1] not in ("language", "parts", "all")
    ):
        print(__doc__, file=sys.stderr)
        return 2

    what, share, folder, revision = arguments
    build = Path(folder).resolve()
    paths = output_of("git", "ls-files", "-z", "--cached", "--others", "--exclude-standard")
    sources = {
        path: Path(path).read_text(encoding="utf-8", errors="replace")
        for path in paths.split("\0")
        if path.endswith(CODE) and Path(path).is_file()
    }
    # A file that changes everything stands for a missing revision
    changed = changed_files(revision) if revision else ["CMakePresets.json"]
    selection = Selection(changed, sources)
    made = programs(build)
    concerned = {name for name, inputs in made.items() if selection.concerns_program(name, inputs)}

    if what == "targets":
        if selection.names:
            # What the tests in tests/lang, docs and benchmarks need
            wanted = ("slang_lang_tests", "test_lang_runner", "slangc")
            concerned |= {name for name in made if PurePosixPath(name).name in wanted}

        print("\n".join(sorted(name for name in concerned if belongs_to(share, name))))
    else:
        for name, program in tests(build):
            if (program in concerned or selection.concerns_test(name)) and belongs_to(
                share, program
            ):
                print(name)

    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
