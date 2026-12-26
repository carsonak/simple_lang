# Contributing

Thank you for helping. This page says how to get a change into `simple_lang`; the longer pages it links to say why things are as they are.

## Set up

```bash
mise install          # cmake, ninja, python, and the programs that check the code
mise run doctor       # names the system packages that are missing
mise run build        # debug build, with AddressSanitizer
mise run test
```

A build takes much memory: with less than 8 GB, set `CMAKE_BUILD_PARALLEL_LEVEL=2`.

## Find your way

| You want to change | Look in |
| --- | --- |
| How source text is read | `lib/lexer`, `lib/parser`, [the grammar](docs/simple_lang.g4) ([lexer](docs/simple_lang_lexer.g4)) |
| What a program means, and most errors | `lib/sema`, [the list of errors](docs/errors/index.md) |
| The machine code of a program | `lib/codegen` |
| Tasks, memory, and what a running program needs | `lib/runtime`, [the runtime of coroutines](docs/compiler/concurrency_runtime.md) |
| The standard library | `std` |
| The rules of the language | `docs/reference` |

[The architecture](docs/architecture_and_bootstrap.md) explains how these parts work together. Please open an issue before you write a new language feature: the design is discussed first.

## Make the change

- **Tests come with it.** A rule of the language is a sentence in `docs/reference` with a name, `<!-- rule: op.hash -->`. Programs in `tests/lang` show what it accepts and what it refuses. [How simple_lang is tested](docs/testing.md) explains the other kinds.
- **A bug fix starts with a test that fails** without the fix.
- **Documentation comes with it** too, and its examples are compiled by the tests.
- **C++** follows a mix of the LLVM and Google guides: 100 columns, `snake_case` for functions, opening braces on the same line, `///` comments with `@brief`. `mise run format` does the layout.
- **Split by what code does**, not by a number of lines.

## Before you open a pull request

```bash
mise run ci
```

This is what GitHub runs for a pull request too. It checks the format, looks for common mistakes, builds with two compilers, and runs the tests that your change concerns. When a test with random programs fails, its output has a line with `SLANG_TEST_KEY`; the same key brings the same programs back.

Commit messages start with a kind and a part, such as `fix(sema): refuse a hash that waits`, and then say why.

Security problems do not belong in a public issue: see [SECURITY.md](SECURITY.md).
