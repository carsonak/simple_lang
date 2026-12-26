#!/usr/bin/env python3
"""Tests scripts/affected_tests.py with a small made-up project."""

import sys
from pathlib import Path

from affected_tests import Selection, belongs_to, compiled_again, tests_in

SOURCES = {
    "include/slang/parser/parser.hpp": '#include "slang/parser/token.hpp"\n',
    "include/slang/parser/token.hpp": "",
    "lib/parser/parser.cpp": '#include "slang/parser/parser.hpp"\n#include "detail/words.hpp"\n',
    "lib/parser/detail/words.hpp": "",
    "lib/sema/sema.cpp": '  #  include "slang/parser/parser.hpp"\n',
    "lib/runtime/coro/task.cpp": '#include "task.hpp"\n',
    "lib/runtime/coro/task.hpp": "",
    "tests/parser/test_parser.cpp": '#include "slang/parser/parser.hpp"\n',
}
PARSER = {"lib/parser/parser.cpp", "tests/parser/test_parser.cpp"}
COMPILER = {"lib/parser/parser.cpp", "lib/sema/sema.cpp", "lib/runtime/coro/task.cpp"}
SIMULATOR = {"lib/runtime/coro/task.cpp"}


def concerned(*changed: str) -> tuple[bool, bool, bool]:
    """Whether the parser's test, the compiler, and the simulator are concerned."""
    selection = Selection(changed, SOURCES)
    return (
        selection.concerns_program("tests/test_parser", PARSER),
        selection.concerns_program("tools/slangc/slangc", COMPILER),
        selection.concerns_program("tests/test_simulator", SIMULATOR),
    )


def readers(*changed: str) -> set[str]:
    """Gives the programs that read one of the files while they run."""
    return Selection(changed, SOURCES).readers


def expect(what: str, got: object, wanted: object) -> bool:
    """Tells when something is not as wanted."""
    if got != wanted:
        print(f"test_affected_tests.py: {what}: {got} instead of {wanted}")

    return got == wanted


def main() -> int:
    """Runs every case."""
    everything = (True, True, True)
    nothing = (False, False, False)
    page = Selection(["docs/guide/errors.md"], SOURCES)
    program = Selection(["tests/lang/types/a.run.sl"], SOURCES)
    results = [
        expect(
            "a header reaches what includes it through another one",
            compiled_again(["include/slang/parser/token.hpp"], SOURCES),
            {path for path in SOURCES if "runtime" not in path and "words" not in path},
        ),
        expect(
            "a header of a folder", concerned("lib/parser/detail/words.hpp"), (True, True, False)
        ),
        expect("one source of the compiler", concerned("lib/sema/sema.cpp"), (False, True, False)),
        expect(
            "a source of the runtime", concerned("lib/runtime/coro/task.hpp"), (False, True, True)
        ),
        expect("the build", concerned("lib/sema/CMakeLists.txt"), everything),
        expect("a preset", concerned("CMakePresets.json"), everything),
        expect("a kind of file nobody thought of", concerned("lib/sema/table.xyz"), everything),
        expect("data of tests", concerned("tests/data/numbers.json"), everything),
        expect("the library", concerned("std/core/core.sl"), (False, True, False)),
        expect("a script", concerned("scripts/format.sh", ".clang-format"), nothing),
        expect("a page", concerned("docs/guide/errors.md"), nothing),
        expect("a page and its examples", page.concerns_test("docs.examples.2"), True),
        expect(
            "a page that a test reads",
            Selection(["docs/reference/systems.md"], SOURCES).concerns_program(
                "tests/test_targets", {"tests/codegen/test_targets.cpp"}
            ),
            True,
        ),
        expect("a source of the compiler", readers("lib/sema/sema.cpp"), {"test_portability"}),
        expect("the grammar", readers("docs/simple_lang.g4"), {"test_lexer"}),
        expect("the lexer grammar", readers("docs/simple_lang_lexer.g4"), {"test_lexer"}),
        expect(
            "the grammar check",
            Selection(["docs/simple_lang.g4"], SOURCES).concerns_test("docs.grammar"),
            True,
        ),
        expect(
            "the grammar script",
            Selection(["tests/grammar/check_grammar.py"], SOURCES).concerns_test("docs.grammar"),
            True,
        ),
        expect("a program", readers("tests/lang/types/a.run.sl"), {"test_targets"}),
        expect("another page", readers("docs/guide/errors.md"), set()),
        expect(
            "a header that Clang reads",
            readers("include/slang/runtime/rt_io.h"),
            {"test_portability", "test_targets"},
        ),
        expect("a page and a language test", page.concerns_test("lang.types"), False),
        expect("a program and its folder", program.concerns_test("lang.types"), True),
        expect("a program and another folder", program.concerns_test("lang.names"), False),
        expect(
            "a moved file",
            concerned("lib/parser/old.cpp", "lib/sema/sema.cpp"),
            (False, True, False),
        ),
    ]
    for program, language in (("tools/slangc/slangc", True), ("tests/test_parser", False)):
        shares = [belongs_to(share, program) for share in ("language", "parts", "all")]
        results.append(expect(f"the share of {program}", shares, [language, not language, True]))

    # What CTest tells about one test that is built, one that is not, and one that is a script
    listing = {
        "tests": [
            {"name": "parser", "command": ["/build/tests/test_parser", "a case"]},
            {"name": "lang.types"},
            {"name": "scripts", "command": ["/usr/bin/bash", "/source/scripts/check.sh"]},
        ]
    }
    results.append(
        expect(
            "tests whose program is not built",
            tests_in(listing, Path("/build")),
            [("parser", "tests/test_parser"), ("scripts", "")],
        )
    )

    if all(results):
        print("test_affected_tests.py: all cases passed")

    return 0 if all(results) else 1


if __name__ == "__main__":
    sys.exit(main())
