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

- The C functions that compiled programs call are documented in `include/slang/runtime/*.h`. `/// @cond` hides their definitions from Doxygen, and a comment in front of each `@cond` says why the section is hidden.

## Pictures in the Documentation

`mise run docs:diagrams` draws `docs/images/<name>.svg` from `docs/diagrams/<name>.toml` (`scripts/diagrams`, which needs only Python). Change the description, never the picture: `mise run lint:files` fails when the two do not fit, and when texts in a picture would cover each other. A page shows a picture with `![what it shows](../images/name.svg)`, and the words in the brackets have to do for a reader who cannot see it.

Every description has a `title` that says in words what the picture shows. Text between backticks is set as code. `accent` is `blue`, `cyan`, `emerald`, `amber`, `violet`, `rose` or `slate`, each with a colour for light and for dark pages.

| Picture | Tables | Keys |
| --- | --- | --- |
| Things that lead to each other | `[[groups]]`, side by side | `label`, `accent`, and `rows` of cards with `id`, `title`, `lines`, `badge`, `accent`, `faded` |
| | `[[edges]]`, the arrows | `from` and `to` as `id.side` or `id.side+20`, `label`, `accent`, `dashed` |
| What happens when, with `kind = "timeline"` | the top of the file | `unit`, `ticks` |
| | `[[panels]]`, one above the other | `label`, `accent`, and `lanes` with a `label` and `bars` with `from`, `to`, `label`, `accent`, `waits` |

## Compilers and Checks

The compiler is built and tested with both Clang and GCC because their warnings, sanitizers, and optimizers catch different bugs. Run the Debug suite with both before merging.

- **Ask for features, not compilers.** `cmake/compiler_options.cmake` probes each warning, sanitizer, and hardening flag and enables what the compiler supports. Code does the same through `slang/support/compiler.h` (`SLANG_LIFETIMEBOUND`, `SLANG_ACCESS`, ...).
- **Debug and RelWithDebInfo** enable AddressSanitizer, UBSan (fatal on every finding), checked standard-library indexing (`_GLIBCXX_ASSERTIONS`), and pattern-initialized locals.
- **Release** keeps `_FORTIFY_SOURCE`, stack protectors, and LTO (use `-DSIMPLE_LANG_ENABLE_LTO=OFF` for faster local relinks).
- **`slangc build`** links with the compiler that built the runtime, since sanitizer runtimes differ across compilers.
- **`--asan` and `--race`** (`build`, `test`) add LLVM's AddressSanitizer or ThreadSanitizer passes and link `libslang_rt_asan.a` or `libslang_rt_tsan.a`. Under `--asan`, each region allocation uses `malloc` so use-after-free, reset, or drop bugs report both allocation and free sites.
- **Precompiled headers** (`lib/pch/`, `cmake/precompiled_headers.cmake`) hold only stable third-party/standard headers (STL, LLVM, Catch2). Every file still includes what it uses: `mise run lint` compiles each without them (preset `lint`) and names those that rely on them.
- **`support::format`** replaces inline `std::format` in compiler translation units to keep build times low.
- **Memory**: with Ninja, CMake caps parallel compile and link jobs to available memory. An installed Catch2 3.8 is reused when found via `CMAKE_PREFIX_PATH`.

- **Formatting and linting**: `mise run format`, `mise run lint` (C++) and `mise run lint:files` (everything else), with the versions pinned in `mise.toml`, see [C++ coding style](coding_style.md#what-the-tools-check).
- **`mise run ci`**, the short checks, is what GitHub runs for each pull request and each push to `main` (`.github/workflows/checks.yml`). A missing program is a failure. A job takes at most 15 minutes, but for clang-tidy after a large change. It runs the tests that the change concerns: `scripts/affected_tests.py` follows the changed files to every source that is compiled again, and from there to each test program that contains one. A change of C++ in the compiler concerns all programs in `tests/lang`, one of the runtime also its simulator, and one of a page only the examples. Code that relies on what was changed without being compiled again is not found this way; the full checks run every test. Two jobs share the tests of the Clang build: one those of the C++ code, the other those that compile programs in the language. `mise run test:changed` does the same while working.
- **`mise run verify`**, the full checks, takes about an hour and must pass before a change is merged. It runs what builds nothing first, then every build, then clang-tidy, and only then the tests, so a mistake that one of the compilers finds is not reported after the tests of another. When something has failed, no further tests run, unless `KEEP_GOING=1` is set. The workflow `Full checks` (`.github/workflows/full.yml`) runs it on GitHub each night when `main` has a commit that has not passed yet, and when somebody starts it. `PARTS="style lint"` runs some parts of either.

| | Short | Full |
| --- | --- | --- |
| Format, scripts, Markdown, documentation | yes | yes |
| Build and tests with Clang | with AddressSanitizer | with AddressSanitizer and UBSan; tests that depend on [timing](../testing.md#what-changes-from-run-to-run) three times |
| Build and tests with GCC | without sanitizers | without sanitizers; on GitHub, and with `PARTS=gcc-sanitizers`, also with AddressSanitizer and UBSan |
| Fuzzers with stored inputs, and with random ones that [change from run to run](../testing.md#what-changes-from-run-to-run) | | yes |
| Programs of `tests/lang` with `--asan` and `--race` | coroutines with `--race` | all, and the examples and `std` |
| Optimised build | | yes |
| clang-tidy | the changed sources, and one source for each changed header | every source that a change concerns |
| Instruction counts | | yes, but not on GitHub, whose processors change |

See [How simple_lang is tested](../testing.md) for the test suites, fuzzers, and instruction-count checks.

## Separate Compilation, REPL & Self-Hosting

- **Separate module compilation & build cache**: Every build checks the full program, then compiles each module independently (in parallel, one `LLVMContext` per module) and caches the result under a key computed from its files, its imports' interfaces, `any_fits`, compiler version, and build options (`lib/driver/build_cache.cpp`). Unoptimized modules emit `.o` objects (which `run` hands directly to ORC `LLJIT`); optimized builds emit ThinLTO bitcode linked via `llvm::lto::LTO` with its own cache (`lib/codegen/thin_lto.cpp`). Generic instances and lifted closures use `linkonce_odr` linkage in each unit that references them.
- **Interactive REPL**: `slangc repl` runs an interactive LLVM ORC `LLJIT` session (`lib/driver/repl.cpp`) supporting top-level expressions, declarations, and imports.
- **Future self-hosting**: rewriting the compiler frontend in `simple_lang` and verifying 3-stage reproducible bootstrap (`stage2 == stage3`) remains a long-term goal after the language, standard library, and networking stack stabilize.
