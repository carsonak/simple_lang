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
| **Support** | `support/logger.hpp`, `support/process.hpp` | `support/{logger,process}.cpp` | Dependency-injected `Logger` (`Trace..Off`), category bitmask filtering (`Driver`, `Source`, `Lexer`, `BigInt`, `Codegen`), CLI flag parsers, and `ScopedPhaseTimer` microsecond timing (`Off` by default with single-branch cost). `run_process` starts a program with a time limit and collects its output; the linker and the language tests use it. |
| **Diagnostics** | `diag/codes.def`, `diag/codes.hpp`, `diag/diagnostic.hpp` | `diag/codes.cpp`, `diag/diagnostic.cpp` | Every code is listed once in `codes.def`; reporting one that is not there does not compile. `DiagnosticEngine` collects diagnostics, and `render_diagnostic` prints them with source lines, carets, and hints, or `render_short` on one line (`--error-format=short`). |
| **Source** | `source/source_buffer.hpp`, `source/source_reader.hpp` | `source/source_buffer.cpp`, `source/source_reader.cpp` | Pre-indexed `O(1)` line slicing and `O(log N)` byte-offset lookup (`SourceBuffer`), plus byte-safe `0xFF` zero-copy/stream `SourceReader`. |
| **BigInt** | `bigint/bigint.hpp` | `bigint/bigint_{core,parse,add_sub,mul,div_pow}.cpp` | Base-$10^9$ arbitrary-precision integer value type with radices `2..62`, auto-prefixes `0b`/`0o`/`0x`/`0z`, Karatsuba multiplication, normalized Knuth Algorithm D division (`checked_divmod` & `checked_divmod_floor`), and `checked_pow`. |
| **Lexer** | `lexer/token.hpp`, `lexer/lexer.hpp` | `lexer/token.cpp`, `lexer/lexer.cpp` | Tokenizes `//` line comments, nested `/* ... */` block comments (`emit_comments` toggle), `0b`/`0o`/`0x`/`0z` integers, escaped strings, keywords (`fun`, `for`, `and`, `or`, `not`), `!=`, accurate `SourceSpan`s, and caret errors. |
| **Driver & CLI** | `driver/driver.hpp` | `driver/{command_line,module_loader,driver,repl}.cpp`, `tools/slangc/main.cpp` | Parses the command line, loads the imported modules, and takes a program through the stages that the command needs: `run`, `build`, `check`, `repl`, `dump tokens\|ast\|hir\|ir`. |
| **Codegen** | `codegen/llvm_context.hpp` | `codegen/llvm_context.cpp` | Wraps LLVM 21 target initialization, `LLVMContext`, `Module` creation, `llvm::verifyModule`, and IR printing (`i64` + arbitrary `iN` types). |

### How files are divided

- **No source file has more than 1,000 lines.** The test `source_file_sizes` checks it and has no list of exceptions. Split by subject, so that code that changes together stays together, and leave room: 400 to 800 lines is a good size.
- **A class too large for one file** has its declarations in an internal header next to the `.cpp` files that define its methods. The header lists the methods under the name of their file.

| Class | Header | Files |
|---|---|---|
| `Parser` | `include/slang/parser/parser.hpp` | `lib/parser/`: one file per kind of syntax |
| `ModuleAnalyzer` | `lib/sema/module_analyzer.hpp` | `lib/sema/`: `declarations`, `type_resolution`, `generics`, `bounds`, `constants`, `conversions`, `scopes`, `statements`, `expressions`, `literals`, `names`, `operators`, `calls`, `builtins`, `patterns` |
| `BorrowPass` | `lib/sema/borrow_pass.hpp` | `lib/sema/borrow_*.cpp` |
| `IrEmitter` | `lib/codegen/ir_emitter_impl.hpp` | `lib/codegen/`: `module_emitter`, `layout`, `values`, `cleanup`, `relocation`, `statements`, `control_flow`, `expressions`, `constants`, `operators`, `calls`, `formatting`, `coroutines`, `closures`, `dynamic_values` |

- The runtime has a header per part, `include/slang/runtime/rt_*.h`; `runtime_abi.h` includes them all.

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

---

### Language tests

`tests/lang` holds one program per file. `slang_lang_tests` (`mise run test:lang`) starts `slangc` for each, with a time limit, so a crash or a hang of the compiler is one failed test. The name says what must happen:

| Name | Must |
|---|---|
| `x.ok.sl` | compile without an error or a warning |
| `x.reject.sl` | give exactly the codes marked `//~ S0041`, on exactly those lines (`//~^` means the line above) |
| `x.trap.sl` | stop with the code in `//@ trap: RT0010` |
| `x.run.sl` | run, print what is in `x.out`, and exit with `//@ exit: n` (0 without it) |
| `x.ir.sl` | have LLVM IR that satisfies its `// CHECK` lines |
| a directory with `slang.toml` | the same for a program of several modules |

- `.run` and `.trap` run twice, in the compiler's process and as an executable built with `-O3`, and must behave the same.
- Beside every rejected or trapping program stands the nearest one that works: the names are equal up to the first dot.
- Header lines are `//@ rule: id`, `args`, `stdin`, `flags`, `exit`, `trap`, and `timeout` (10 seconds without it).
- `SLANG_BLESS=1` rewrites the `.out` files. Expected codes are only changed by hand.

`slang_lang_tests --asan` (or `--race`) runs the same programs built with that flag of `slangc build`; `mise run verify` does both, also for `std`.

**Examples in documents are tests too.** `slang_lang_tests --examples <paths>` compiles every block marked `slang` of Markdown files and of the `///` comments of `.sl` files. A mark after the language says what must happen: `reject=S0041`, `run`, `trap=RT0010`, `test` (given to `slangc test`), or `ignore=reason`. A block marked `text output` after it is the expected output.

**`std` is tested in its own language**: `*_test.sl` files beside the code, run by `slangc test std`.

### Generated programs and fuzzing

`tests/fuzz` checks programs that nobody wrote, in two ways:

- `programs`: a generator makes valid programs, which must be accepted, print the same at `-O0` and `-O3`, and run clean with `--asan`. A change that adds a feature to the language adds it to `generator.cpp`.
- `frontend`: the tokens of programs from `tests/lang` are changed. The compiler may reject the result, but must not crash, hang, take memory without end, or make invalid IR.

The ordinary suite checks the stored inputs and a few random ones with `slang_fuzz_replay`, which needs no fuzzer and names the `--seed` that fails. `mise run fuzz frontend 300` searches with libFuzzer, guided by the code that each input reaches. The reduced input of a bug found this way becomes a test in `tests/lang`, or in `tests/fuzz/corpus` when it shows no rule.

**Codes, rules, and pages stay together.** A rule in `docs/` has an id in a comment, `<!-- rule: ref.outlive -->`, which its tests name; `accept-only` follows the id when no program can break the rule. Every code has a page in `docs/errors` with a failing and a working example; `slangc explain` prints it. A test compares all of these with the sources and reports what is missing. Known gaps are listed in `tests/lang/known_gaps.txt`, and an entry that is no longer a gap also fails the test.

---

## 6. Partial Compilation (`.slmod`), Self-Hosting & REPL Roadmap

1. **Front-to-Back Pipeline Stages (Planned Next)**:
   - **Pass 1 (Module Indexer)**: Parse directories defined in `slang.toml`, index all top-level `fun`, `struct`, `enum`, `interface`, and `type` declarations in order-independent symbol tables, and resolve imports along an acyclic DAG.
   - **Pass 2 (HIR, Ownership & Lifetime Lowering)**: Typecheck generics `![T]`, verify move/region dominance, insert generation checks where dominance isn't statically proven, elaborate reverse-lexical `Drop` glue, and split `allocates = true` context-passing boundaries.
   - **Pass 3 (LLVM 21 Backend & `.slmod`)**: Emit dual `$sync`/`$coro` LLVM IR, run LLVM O2/LTO passes, write `module.o` + binary `.slmod` interface caches so unchanged modules never recompile.
2. **3-Stage Bootstrap**:
   - **Stage 0**: Compiler written in C++23 (`slangc`) built against LLVM 21.
   - **Stage 1**: Rewrite the compiler frontend and LLVM-C/MLIR bindings in `simple_lang`, compiled by Stage 0.
   - **Stage 2 / 3**: Compile the `simple_lang` compiler with Stage 1 (`slangc-stage2`) and verify reproducible object-identity (`stage2 == stage3`).
3. **Interactive LLVM ORC JIT REPL**:
   - Leverage `SourceReader` + incremental lexer/parser state paired with LLVM 21 ORC `LLJIT` to compile and execute top-level expressions, `fun` definitions, and `cor` tasks live in a terminal playground.
