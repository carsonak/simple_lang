# Building, Checks & Separate Compilation

## Instrumentation & Benchmarking

Every library component is free of mutable globals and takes explicit `Logger*` and `DiagnosticEngine&` dependencies so unit tests and micro-benchmarks run in-memory without subprocess or filesystem overhead.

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

## Code Documentation (`Doxygen` & `-Wdocumentation`)

- Public headers (`include/slang/`), internal headers (`lib/*/*.hpp`), and internal `.cpp` helper functions carry `///` Doxygen comments (`@file`, `@brief`, `@param`, `@return`, `@note`, `@invariant`) matching `Doxyfile` (`JAVADOC_AUTOBRIEF = NO`).
- Do not duplicate header API doc blocks on `.cpp` method definitions; use concise inline comments in `.cpp` files to explain non-obvious invariants.
- Verify zero documentation warnings with Clang `-Wdocumentation` (under `-Werror`) and Doxygen:
  ```bash
  doxygen Doxyfile
  ```

## Compilers and Checks

The compiler is built and tested with both Clang and GCC because their warnings, sanitizers, and optimizers catch different bugs. Run the Debug suite with both before merging.

- **Ask for features, not compilers.** `cmake/compiler_options.cmake` probes each warning, sanitizer, and hardening flag and enables what the compiler supports. Code does the same through `slang/support/compiler.h` (`SLANG_LIFETIMEBOUND`, `SLANG_ACCESS`, ...).
- **Debug and RelWithDebInfo** enable AddressSanitizer, UBSan (fatal on every finding), checked standard-library indexing (`_GLIBCXX_ASSERTIONS`), and pattern-initialized locals.
- **Release** keeps `_FORTIFY_SOURCE`, stack protectors, and LTO (use `-DSIMPLE_LANG_ENABLE_LTO=OFF` for faster local relinks).
- **`slangc build`** links with the compiler that built the runtime, since sanitizer runtimes differ across compilers.
- **`--asan` and `--race`** (`build`, `test`) add LLVM's AddressSanitizer or ThreadSanitizer passes and link `libslang_rt_asan.a` or `libslang_rt_tsan.a`. Under `--asan`, each region allocation uses `malloc` so use-after-free, reset, or drop bugs report both allocation and free sites.
- **Precompiled headers** (`lib/pch/`, `cmake/precompiled_headers.cmake`) hold only stable third-party/standard headers (STL, LLVM, Catch2). Every file still includes what it uses (verified by Release builds, which disable PCH, or `-DCMAKE_DISABLE_PRECOMPILE_HEADERS=ON`).
- **`support::format`** replaces inline `std::format` in compiler translation units to keep build times low.
- **Memory**: with Ninja, CMake caps parallel compile and link jobs to available memory. An installed Catch2 3.8 is reused when found via `CMAKE_PREFIX_PATH`.

- **Formatting and linting**: `mise run format` and `mise run lint` (clang-format and clang-tidy, versions pinned in `mise.toml`), see [C++ coding style](coding_style.md).
- **On GitHub**, `.github/workflows/checks.yml` runs the parts of `scripts/verify.sh` side by side, for each pull request and the newest commit of `main`. `PARTS="style lint" mise run verify` runs some of them on your machine.

See [How simple_lang is tested](../testing.md) for the test suites, fuzzers, and instruction-count checks.

## Separate Compilation, REPL & Self-Hosting

- **Separate module compilation & build cache**: Every build checks the full program, then compiles each module independently (in parallel, one `LLVMContext` per module) and caches the result under a key computed from its files, its imports' interfaces, `any_fits`, compiler version, and build options (`lib/driver/build_cache.cpp`). Unoptimized modules emit `.o` objects (which `run` hands directly to ORC `LLJIT`); optimized builds emit ThinLTO bitcode linked via `llvm::lto::LTO` with its own cache (`lib/codegen/thin_lto.cpp`). Generic instances and lifted closures use `linkonce_odr` linkage in each unit that references them.
- **Interactive REPL**: `slangc repl` runs an interactive LLVM ORC `LLJIT` session (`lib/driver/repl.cpp`) supporting top-level expressions, declarations, and imports.
- **Future self-hosting**: rewriting the compiler frontend in `simple_lang` and verifying 3-stage reproducible bootstrap (`stage2 == stage3`) remains a long-term goal after the language, standard library, and networking stack stabilize.
