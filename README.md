# simple_lang

`simple_lang` (`slangc`) is an arbitrary-precision programming language and LLVM 21 compiler foundation written in **C++23** (`-fno-exceptions`). It combines arbitrary-precision and arbitrary bit-width integers (`bigint`, `i1..i512`, `u1..u512`) with GC-free region memory management and dual-entry stackless coroutines.

## Prerequisites

- CMake 3.27+ (or `mise install` via [mise.toml](mise.toml) for portable CLI tools `cmake`, `ninja`, `python`, `clang-format`, and `clang-tidy`)
- C++23 compiler (Clang 21+ or GCC 15+) and LLVM 21 (`llvm-config-21` / `LLVMConfig.cmake` with `libLLVM`) via your OS package manager
- Doxygen (`doxygen Doxyfile`) for generating API documentation
- Network access on first configure if Catch2 v3.8.0 is fetched via CMake `FetchContent`

## Repository Layout

```text
├── cmake/                  # C++23 / sanitizer options & LLVM 21 / Catch2 setup
├── docs/                   # Language specification, memory and coroutine design, grammar
│   ├── guide/              # Teaches the language from the beginning
│   └── errors/             # What each error means, what causes it, and how to fix it
├── include/slang/          # Public C++23 headers (support, diag, source, bigint, lexer, driver, codegen)
├── lib/                    # Modular C++23 library implementations
├── tools/slangc/           # compiler CLI binary entry point
├── benchmarks/kernels/     # Small programs in simple_lang, Go, Rust and Python, to compare speed
├── scripts/                # Standalone helper & encoding scripts
└── tests/                  # Tests of the compiler's parts (Catch2) and micro-benchmarks
    └── lang/               # Programs that say in comments what must happen
```

## Install

With the prerequisites above, and `clang++` or `g++` to link programs:

```bash
CXX=clang++-21 cmake --preset release -DSIMPLE_LANG_ENABLE_TESTING=OFF
cmake --build --preset release
cmake --install release --component slangc --prefix ~/.local
```

This makes `~/.local/bin/slangc` and `~/.local/lib/slang`, which holds the standard library and the runtime. `slangc` finds them from where it is, so both can be moved together. It still needs the shared library of LLVM 21. When `~/.local/bin` is in your `PATH`, try it:

```bash
echo 'fun main() { println("Hello!"); }' > hello.sl
slangc run hello.sl
```

To remove it, delete `~/.local/bin/slangc` and `~/.local/lib/slang`.

## Building, Testing & Benchmarking

```bash
mise install          # cmake, ninja, python, and the programs that check the code
mise run doctor       # names the system packages that are missing
mise run build        # debug build with ASan + UBSan
mise run test
mise run ci           # the short checks, which GitHub runs too
mise run verify       # everything a change must pass before it is merged, about an hour
```

| Task | Does |
| --- | --- |
| `doctor` | Checks the tools that the system's package manager provides |
| `configure`, `build`, `test` | The `debug` preset |
| `test:lang [path]` | The programs in `tests/lang`, or those in a directory or file of it |
| `test:concurrency [path]` | The quick check for coroutines: worker counts, `--asan`, `--race`, and the simulator of the scheduler |
| `test:gcc`, `test:release` | The same tests with GCC, and optimised |
| `fuzz <target> [seconds]` | Searches for programs that the compiler handles wrongly; `target` is `programs`, `references`, `rejected` or `frontend` |
| `bench:count` | Fails when the kernels run more instructions than the stored counts |
| `bench:compare [kernels]` | Time and memory of the kernels beside Go and Rust |
| `format`, `format:check` | Formats code, scripts and settings, or tells what is not formatted |
| `lint [files]` | Looks for mistakes with clang-tidy: in what differs from `main`, in the files named, or with `--all` everywhere |
| `lint:files` | Looks for mistakes in everything but C++: scripts, the workflow, data, Markdown |
| `ci` | The short checks, which GitHub runs for each push: format, mistakes in changed files, documentation, and the tests that the changes concern, with Clang and AddressSanitizer and with GCC. A missing program is a failure |
| `verify` | Everything: also the tests with sanitizers, those that depend on timing three times, the fuzzers, the optimised build, clang-tidy for every source that a change concerns, and the instruction counts. `QUICK=1` repeats no tests, and `SLANG_TEST_KEY=<n>` brings back the random programs of an earlier run. `PARTS="style debug"` runs only some parts, of `ci` too |
| `bench` | Catch2 micro-benchmarks |
| `docs` | API documentation; fails on undocumented symbols |

`slangc` is then in `debug/tools/slangc/`. It is built with `clang++-21` unless `CXX` names another compiler. Without `mise`, use the CMake presets directly:

```bash
CXX=clang++-21 cmake --preset debug
cmake --build --preset debug
ctest --preset debug
```

See [Compilers and checks](docs/compiler/building_and_checks.md#compilers-and-checks) for how warnings, sanitizers, and attributes are chosen.

## Using `slangc`

| Command | Does |
| --- | --- |
| `slangc run [f.sl] [-- args]` | Runs a program, which is a file with `fun main` and the files beside it that have none, and exits with the status of its `main`. Without a file, runs the one that `entry` in `slang.toml` names; a directory works too |
| `slangc build [f.sl] [-o out]` | Makes an executable; `--emit=obj\|ir\|hir\|ast\|tokens\|layout` makes an object file, prints what one stage of the compiler made, or the size of each type and stack frame. Takes the same as `run` |
| `slangc check [f.sl ...]` | Reports errors without making anything |
| `slangc test [paths]` | Runs the functions marked `@[test]` in files named `*_test.sl`; `--filter=text` picks some by name, `--fail-fast` stops at the first failure |
| `slangc build --asan`, `--race` | Makes a program that reports uses of freed memory, or data races, caused by mistakes in `@[unsafe]` functions; also for `test` |
| `slangc explain S0041` | Shows what an error means, with a wrong and a right example |
| `slangc repl` | Reads, evaluates, and prints, one line at a time |

A file named `-` is read from standard input. `slangc help` lists the commands, `slangc help build` (or `slangc build --help`) the options of one, and `slangc --version` gives the version.

## Integer Bases & Syntax Highlights

- **Radices `2..62`**: Decimal by default; `0b` (binary), `0o` (octal), `0x` (hex), and `0z` (base 62 `[0-9A-Za-z]`). Explicit radix parsing uses `[0-9A-Z]` for bases `11..36` and extends with `[a-z]` for bases `37..62`.
- **Comments**: `//` line comments and arbitrarily nested `/* ... */` block comments.
- **Control & Memory**: `fun` declarations, unified `for` loops (`then` / `finally`), prefix `:label` blocks, explicit `yield`, deterministic `Drop`-driven `{}` scopes, `Region` arenas, and call-site `cor` coroutines.

## Documentation

Start with [the guide](docs/guide/first_program.md). [The table of contents](docs/SUMMARY.md) lists everything.

- [List of errors](docs/errors/index.md), also from `slangc explain`
- [Consolidated Language Specification](docs/specification.md)
- [Memory Model & Coroutines Architecture](docs/memory_and_coroutines.md)
- [How simple_lang is tested](docs/testing.md)
- [How to contribute](CONTRIBUTING.md)
- [Compiler Architecture & Bootstrap Roadmap](docs/architecture_and_bootstrap.md)
- [ANTLR4 Formal Grammar](docs/simple_lang.g4) ([lexer](docs/simple_lang_lexer.g4))
