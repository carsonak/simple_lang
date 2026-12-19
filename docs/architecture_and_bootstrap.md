# `simple_lang` Compiler Architecture, Tooling & Bootstrap Roadmap

This document maps the C++23 compiler pipeline (`slang` / `slangc`), subsystem boundaries, diagnostics/logging infrastructure, benchmarking setup, and self-hosting roadmap.

---

## 1. Subsystem Dependency Architecture

```mermaid
flowchart TD
    SLANGC["tools/slangc (CLI Entry)"] --> DRIVER["slang::driver"]
    DRIVER --> LEXER["slang::lexer"]
    DRIVER --> SOURCE["slang::source"]
    DRIVER --> DIAG["slang::diag"]
    DRIVER --> SUPPORT["slang::support"]
    LEXER --> SOURCE
    LEXER --> DIAG
    LEXER --> SUPPORT
    DIAG --> SOURCE
    CODEGEN["slang::codegen"] --> SUPPORT
    CODEGEN --> LLVM["LLVM 21 (libLLVM-21.so)"]
    BIGINT["slang::bigint"]
```

All C++23 targets build under **`-fno-exceptions`**, **`-Wall -Wextra -Wpedantic -Wformat=2 -Wshadow -Werror`**, and use `std::expected<T, E>` / `DiagnosticEngine` for fallible control flow.

---

## 2. Repository Layout & Implemented Components

| Component | Headers (`include/slang/`) | Implementation (`lib/`) | Responsibility |
|---|---|---|---|
| **Support** | `support/logger.hpp`, `support/process.hpp`, `support/spelling.hpp` | `support/{logger,process,spelling}.cpp` | Dependency-injected `Logger` (`Trace..Off`), category bitmask filtering (`Driver`, `Source`, `Lexer`, `BigInt`, `Codegen`), CLI flag parsers, and `ScopedPhaseTimer` microsecond timing (`Off` by default with single-branch cost). `run_process` starts a program with a time limit and collects its output; the linker and the language tests use it. `Closest` finds the name that a misspelt one was meant to be, for messages and the command line. |
| **Diagnostics** | `diag/codes.def`, `diag/codes.hpp`, `diag/diagnostic.hpp` | `diag/codes.cpp`, `diag/diagnostic.cpp` | Every code is listed once in `codes.def`; reporting one that is not there does not compile. `DiagnosticEngine` collects diagnostics, and `render_diagnostic` prints them with source lines, carets, and hints, or `render_short` on one line (`--error-format=short`). |
| **Source** | `source/source_buffer.hpp`, `source/source_reader.hpp` | `source/source_buffer.cpp`, `source/source_reader.cpp` | Pre-indexed `O(1)` line slicing and `O(log N)` byte-offset lookup (`SourceBuffer`), plus byte-safe `0xFF` zero-copy/stream `SourceReader`. |
| **BigInt** | `bigint/bigint.hpp` | `bigint/bigint_{core,parse,add_sub,mul,div_pow}.cpp` | Base-$10^9$ arbitrary-precision integer value type with radices `2..62`, auto-prefixes `0b`/`0o`/`0x`/`0z`, Karatsuba multiplication, normalized Knuth Algorithm D division (`checked_divmod` & `checked_divmod_floor`), and `checked_pow`. |
| **Lexer** | `lexer/token.hpp`, `lexer/lexer.hpp` | `lexer/token.cpp`, `lexer/lexer.cpp` | Tokenizes `//` line comments, nested `/* ... */` block comments (`emit_comments` toggle), `0b`/`0o`/`0x`/`0z` integers, escaped strings, keywords (`fun`, `for`, `and`, `or`, `not`), `!=`, accurate `SourceSpan`s, and caret errors. |
| **Driver & CLI** | `driver/driver.hpp`, `codegen/layout_report.hpp` | `driver/{command_line,module_loader,driver,repl}.cpp`, `tools/slangc/main.cpp` | Parses the command line, loads the imported modules, and takes a program through the stages that the command needs: `run`, `build` (with `--emit=exe\|obj\|ir\|hir\|ast\|tokens\|layout`), `check`, `test`, `explain`, `repl`. The commands and options are described once, in tables in `command_line.cpp`, from which the parser, the help of each command, and the suggestions for misspelt words come. |
| **Codegen** | `codegen/llvm_context.hpp` | `codegen/llvm_context.cpp` | Wraps LLVM 21 target initialization, `LLVMContext`, `Module` creation, `llvm::verifyModule`, and IR printing (`i64` + arbitrary `iN` types). |

### How files are divided

- **No source file has more than 700 lines of code.** Blank lines and comments do not count, so documentation never pushes a file over. The test `source_file_sizes` checks it and has no list of exceptions. Split by subject, so that code that changes together stays together, and leave room: 300 to 550 lines of code is a good size.
- **A class too large for one file** has its declarations in an internal header next to the `.cpp` files that define its methods. The header lists the methods under the name of their file.

| Class | Header | Files |
|---|---|---|
| `Parser` | `include/slang/parser/parser.hpp` | `lib/parser/`: one file per kind of syntax |
| `ModuleAnalyzer` | `lib/sema/module_analyzer.hpp` | `lib/sema/`: `declarations`, `type_resolution`, `generics`, `bounds`, `constants`, `conversions`, `scopes`, `statements`, `expressions`, `literals`, `names`, `operators`, `calls`, `builtins`, `patterns` |
| `BorrowPass` | `lib/sema/borrow_pass.hpp` | `lib/sema/borrow_*.cpp` |
| `IrEmitter` | `lib/codegen/ir_emitter_impl.hpp` | `lib/codegen/`: `module_emitter`, `layout`, `values`, `cleanup`, `relocation`, `statements`, `control_flow`, `expressions`, `constants`, `operators`, `calls`, `formatting`, `coroutines`, `closures`, `dynamic_values` |

- The runtime has a header per part, `include/slang/runtime/rt_*.h`; `runtime_abi.h` includes them all.

### The command line

`slangc` follows the [Command Line Interface Guidelines](https://clig.dev), the POSIX utility conventions and the GNU coding standards:

- **A command is an action** (`run`, `build`, `check`, `test`, `explain`, `repl`, `help`). Options change how it is done, and the arguments after it are all of one kind: files, paths, or codes. A choice between kinds of output is an option (`build --emit=ir`), never a second word.
- **Options** are `--name`, with a value as `--name=value` or `--name value`; `-o <path>`, `-g`, `-O0` to `-O3` and `-h` are the short ones. An option given to a command that does not take it is an error that names the commands that do.
- **Help**: `slangc help`, `-h` and `--help` everywhere; `slangc help build` and `slangc build --help` show the options of one command. `slangc --version` gives the version. Help lines fit 80 columns.
- **Mistakes** get the nearest command or option (`did you mean 'build'?`). A spelling that was replaced (`dump ir`, `--emit-obj`) is an error that names its replacement, so scripts fail loudly instead of doing something else.
- **Streams and status**: what the command makes goes to standard output, messages to standard error; a file named `-` is standard input. The exit status is 0 on success and 1 on an error, or that of the program for `run`.

All commands and options are described once, in the tables of `lib/driver/command_line.cpp`; the parser, the help, and the suggestions come from them.

---

## 3. Instrumentation & Benchmarking

Every library component is pure, stateless-global-free, and accepts explicit `Logger*` and `DiagnosticEngine&` dependencies so unit tests and micro-benchmarks run in-memory without subprocess or filesystem overhead.

### Enabling Benchmarks & Phase Logs
- Build benchmarks with Catch2 `BENCHMARK`:
  ```bash
  cmake --preset release -DSIMPLE_LANG_ENABLE_BENCHMARKS=ON
  cmake --build --preset release -j
  ./release/tests/slang_benchmarks "[!benchmark]"
  ```
- Inspect phase timing and token traces on any input file with `slangc`:
  ```bash
  slangc check --log-level=debug --log-filter=driver,lexer example.sl
  ```

---

## 4. Code Documentation (`Doxygen` & `-Wdocumentation`)

- All public headers (`include/slang/`), internal headers (`lib/*/*_internal.hpp`), and internal `.cpp` helper functions carry `///` Doxygen comments (`@file`, `@brief`, `@param`, `@return`, `@note`, `@invariant`) matching `Doxyfile` (`JAVADOC_AUTOBRIEF = NO`).
- Do not duplicate header API doc blocks on `.cpp` method definitions; use concise inline comments in `.cpp` files to explain non-obvious algorithmic invariants.
- Verify zero documentation warnings with both Clang `-Wdocumentation` (enabled under `-Werror`) and Doxygen:
  ```bash
  doxygen Doxyfile
  ```

---

## 5. Compilers and Checks

The code is built and tested with both Clang and GCC, because their warnings, sanitizers, and optimizers find different bugs. Run the Debug suite with both before merging.

- **Ask for features, not compilers.** `cmake/compiler_options.cmake` tries each warning, sanitizer, and hardening flag and keeps those the compiler accepts. To use a new flag, add it to the list; a compiler without it is unaffected. Code does the same through `slang/support/compiler.h`, whose macros (`SLANG_LIFETIMEBOUND`, `SLANG_ACCESS`, ...) expand to an attribute or to nothing. Comparing `__clang__` or version numbers is a last resort.
- **Debug and RelWithDebInfo** look for bugs: AddressSanitizer, UBSan, checked indexes in the standard library (`_GLIBCXX_ASSERTIONS`), and uninitialized variables filled with a pattern. Every UBSan finding ends the program, so a test cannot pass with one.
- **Release** keeps `_FORTIFY_SOURCE` and stack protectors. It uses link-time optimization, so that speed is measured at its best; `-DSIMPLE_LANG_ENABLE_LTO=OFF` relinks faster while working on it.
- **`slangc build`** links with the compiler that built the runtime, since sanitizer libraries differ between compilers.
- **`--asan` and `--race`** (`build`, `test`) add LLVM's AddressSanitizer or ThreadSanitizer passes after optimizing, and link `libslang_rt_asan.a` or `libslang_rt_tsan.a`: the runtime built once more with the same sanitizer. In the first, each block of a region comes from `malloc`, so a use after a free, a reset, or a drop is reported with the places of both.
- **Precompiled headers** (`lib/pch/`, `cmake/precompiled_headers.cmake`) hold only headers that never change: the standard library, LLVM, and Catch2. Each file still includes what it uses; check with `-DCMAKE_DISABLE_PRECOMPILE_HEADERS=ON`.
- **`support::format`** replaces `std::format` in the compiler. `std::format` is inline, so every file that calls it compiles the code for all types that can be formatted.
- **Memory.** With Ninja, CMake limits parallel compile and link jobs to what the machine's memory allows; this affects only how long a build takes. An installed Catch2 3.8 is used when CMake finds one, and built from source otherwise.

How the language, the compiler and their speed are tested is in [How simple_lang is tested](testing.md).

---

## 6. Partial Compilation (`.slmod`), Self-Hosting & REPL Roadmap

1. **Front-to-Back Pipeline Stages (Planned Next)**:
   - **Pass 1 (Module Indexer)**: Parse directories defined in `slang.toml`, index all top-level `fun`, `struct`, `enum`, `interface`, and `type` declarations in order-independent symbol tables, and resolve imports along an acyclic DAG.
   - **Pass 2 (HIR, Ownership & Lifetime Lowering)**: Typecheck generics `![T]`, verify move/region dominance, insert generation checks where dominance isn't statically proven, elaborate reverse-lexical `Drop` glue, and split `allocates = true` context-passing boundaries.
   - **Pass 3 (LLVM 21 Backend & `.slmod`)**: Emit dual `$sync`/`$coro` LLVM IR, run LLVM O2/LTO passes, write `module.o` + binary `.slmod` interface caches so unchanged modules never recompile. Today each module is compiled on its own (in parallel, one LLVM context each) and cached under a key of its files, the interface keys of its imports, the compiler, and the code options (`lib/driver/build_cache.cpp`). Unoptimised modules are objects, which `run` hands straight to the JIT; optimised ones are ThinLTO bitcode with a summary, linked by `lto::LTO` with its own cache (`lib/codegen/thin_lto.cpp`). Generic instances and closures are made `linkonce_odr` in each module that uses them. The `.slmod` file that `--emit=obj` writes is not read by any build: the cache needs no interface file, because every build checks the whole program, which costs about a tenth of a build.
2. **3-Stage Bootstrap**:
   - **Stage 0**: Compiler written in C++23 (`slangc`) built against LLVM 21.
   - **Stage 1**: Rewrite the compiler frontend and LLVM-C/MLIR bindings in `simple_lang`, compiled by Stage 0.
   - **Stage 2 / 3**: Compile the `simple_lang` compiler with Stage 1 (`slangc-stage2`) and verify reproducible object-identity (`stage2 == stage3`).
3. **Interactive LLVM ORC JIT REPL**:
   - Leverage `SourceReader` + incremental lexer/parser state paired with LLVM 21 ORC `LLJIT` to compile and execute top-level expressions, `fun` definitions, and `cor` tasks live in a terminal playground.
