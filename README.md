# simple_lang

`simple_lang` (`slangc`) is an arbitrary-precision programming language and LLVM 21 compiler foundation written in **C++23** (`-fno-exceptions`). It combines arbitrary-precision and arbitrary bit-width integers (`bigint`, `i1..i65535`, `u1..u65535`) with GC-free region memory management and dual-entry stackless coroutines.

## Prerequisites

- CMake 3.27+ (or `mise install` via [mise.toml](mise.toml) for portable CLI tools `cmake`, `ninja`, and `python`)
- C++23 compiler (Clang 21+ or GCC 15+) and LLVM 21 (`llvm-config-21` / `LLVMConfig.cmake` with `libLLVM`) via your OS package manager
- Doxygen (`doxygen Doxyfile`) for generating API documentation
- Network access on first configure if Catch2 v3.8.0 is fetched via CMake `FetchContent`

## Repository Layout

```text
├── cmake/                  # C++23 / sanitizer options & LLVM 21 / Catch2 setup
├── docs/                   # Consolidated language spec, memory/coro design, ANTLR4 grammar
├── include/slang/          # Public C++23 headers (support, diag, source, bigint, lexer, driver, codegen)
├── lib/                    # Modular C++23 library implementations
├── tools/slangc/           # compiler CLI binary entry point
├── scripts/                # Standalone helper & encoding scripts
└── tests/                  # Catch2 v3 unit test suites, test vectors, and micro-benchmarks
```

## Building, Testing & Benchmarking

Configure, build, and run unit tests using CMake presets:

```bash
# Debug build with ASan + UBSan
CXX=clang++-21 cmake --preset debug
cmake --build --preset debug -j
ctest --preset debug --output-on-failure

# The same with GCC: each compiler finds bugs that the other misses
cmake --preset debug-gcc
cmake --build --preset debug-gcc -j
ctest --preset debug-gcc --output-on-failure

# Release build with Catch2 micro-benchmarks
CXX=clang++-21 cmake --preset release -DSIMPLE_LANG_ENABLE_BENCHMARKS=ON
cmake --build --preset release -j
ctest --preset release --output-on-failure
./release/tests/slang_benchmarks "[!benchmark]"

# Generate API documentation (fails on undocumented symbols or parameter mismatches)
doxygen Doxyfile
```

Common workflows are also available as `mise` tasks (`mise run build`, `test`, `test:gcc`, `test:release`, `bench`, `docs`). See [Compilers and checks](docs/architecture_and_bootstrap.md#5-compilers-and-checks) for how warnings, sanitizers, and attributes are chosen.

## `slangc` CLI Options

| Flag | Description |
| --- | --- |
| `-h`, `--help` | Show CLI usage information |
| `--emit-comments` | Include `//` and nested `/* ... */` comment tokens in output |
| `--no-tokens` | Suppress token stream output (diagnostics still render to stderr) |
| `--log-level=<lvl>` | Configure compiler logging (`trace`, `debug`, `info`, `warn`, `error`, `off`) |
| `--log-filter=<cats>` | Comma-separated categories (`driver`, `source`, `lexer`, `bigint`, `codegen`, `all`) |

## Integer Bases & Syntax Highlights

- **Radices `2..62`**: Decimal by default; `0b` (binary), `0o` (octal), `0x` (hex), and `0z` (base 62 `[0-9A-Za-z]`). Explicit radix parsing uses `[0-9A-Z]` for bases `11..36` and extends with `[a-z]` for bases `37..62`.
- **Comments**: `//` line comments and arbitrarily nested `/* ... */` block comments.
- **Control & Memory**: `fun` declarations, unified `for` loops (`then` / `finally`), prefix `:label` blocks, explicit `yield`, deterministic `Drop`-driven `{}` scopes, `Region` arenas, and call-site `cor` coroutines.

## Documentation

- [Consolidated Language Specification](docs/specification.md)
- [Memory Model & Coroutines Architecture](docs/memory_and_coroutines.md)
- [Compiler Architecture & Bootstrap Roadmap](docs/architecture_and_bootstrap.md)
- [ANTLR4 Formal Grammar](docs/simple_lang.g4)
