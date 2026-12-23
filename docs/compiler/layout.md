# Compiler Architecture & Layout

`slangc` is a C++23 compiler targeting LLVM 21. All C++23 targets build with `-fno-exceptions`, strict warnings (`-Wall -Wextra -Wpedantic -Wformat=2 -Wshadow -Werror`), and `std::expected<T, E>` / `DiagnosticEngine` for error handling.

## Subsystem Dependency Architecture

```mermaid
flowchart TD
    SLANGC["tools/slangc (CLI)"] --> DRIVER["slang::driver"]
    DRIVER --> MODULE["slang::module"]
    DRIVER --> LEXER["slang::lexer"]
    DRIVER --> PARSER["slang::parser"]
    DRIVER --> SEMA["slang::sema"]
    DRIVER --> HIR["slang::hir"]
    DRIVER --> CODEGEN["slang::codegen"]
    PARSER --> AST["slang::ast"]
    PARSER --> LEXER
    SEMA --> AST
    SEMA --> HIR
    HIR --> AST
    CODEGEN --> HIR
    CODEGEN --> RUNTIME["slang::runtime"]
    CODEGEN --> LLVM["LLVM 21"]
    LEXER --> SOURCE["slang::source"]
    LEXER --> DIAG["slang::diag"]
    AST --> BIGINT["slang::bigint"]
    DIAG --> SOURCE
```

## Repository Layout

| Component | Public Headers (`include/slang/`) | Implementation (`lib/`) | Responsibility |
| --- | --- | --- | --- |
| **Support** | `support/{compiler.h,format.hpp,logger.hpp,process.hpp,spelling.hpp}` | `support/*.cpp` | Compiler attribute macros, out-of-line `support::format`, category-filtered `Logger`, timed `run_process`, and `Closest` typo suggestions. |
| **Source** | `source/{source_buffer,source_reader}.hpp` | `source/*.cpp` | Pre-indexed line slicing / byte-offset lookup (`SourceBuffer`) and byte-safe `SourceReader`. |
| **Diagnostics** | `diag/{codes.def,codes.hpp,diagnostic.hpp,explain.hpp}` | `diag/*.cpp` | Exhaustive diagnostic code registry (`codes.def`), `DiagnosticEngine` with forward-declared `Code`, caret/short rendering, and `slangc explain` lookup. |
| **BigInt** | `bigint/{bigint,bigrat,bigfloat}.hpp` | `bigint/*.cpp` | Arbitrary-precision integers (`base 10^9`, radices `2..62`, Karatsuba, Knuth Alg. D), rationals, and floats. |
| **Lexer & AST** | `lexer/*.hpp`, `ast/{fwd,arena,operators,prelude,types,patterns,expressions,statements,declarations,ast_printer}.hpp` | `lexer/*.cpp`, `ast/*.cpp` | UTF-8 tokenization, bump-arena AST nodes split into narrow headers, and S-expression AST printer. |
| **Parser** | `parser/parser.hpp` | `parser/*.cpp` | Recursive-descent + Pratt expression parser split by grammar construct. |
| **HIR** | `hir/{fwd,types,expressions,statements,items,module,drop_info,hir_printer,packed,verifier,walk}.hpp` | `hir/*.cpp` | Interned semantic types, typed HIR nodes with out-of-line `std::default_delete`, HIR printer, walker, and pre-codegen verifier. |
| **Sema** | `sema/sema.hpp` | `sema/*.{hpp,cpp}` | Order-independent Pass 1 declarations, Pass 2 HIR lowering, ownership, borrow checking, and type checking. |
| **Codegen** | `codegen/{ir_emitter,jit_engine,layout_report,llvm_context,object_emitter,pass_pipeline,thin_lto}.hpp` | `codegen/*.{hpp,cpp}` | LLVM 21 IR lowering, ORC LLJIT execution, ThinLTO bitcode/object emission, and struct layout reporting. |
| **Runtime** | `runtime/rt_*.h`, `runtime/runtime_abi.h` | `runtime/*.cpp` | C ABI runtime for regions, arenas, channels, tasks, formatting, bignums, OS I/O, and stack traces (built in plain, ASan, and TSan variants). |
| **Module & Driver** | `module/*.hpp`, `driver/driver.hpp` | `module/*.cpp`, `driver/*.{hpp,cpp}`, `tools/slangc/main.cpp` | `slang.toml` / `slang.lock` manifests, module loading, per-module build cache, REPL, and CLI orchestration. |

## Differences between systems

One compiler makes code for every system, while the runtime is compiled once for each. So a number that differs between systems has one of these sources and is written nowhere else:

- **The compiler** asks LLVM's data layout of the system chosen with `--target`, mostly through `IrEmitter::size_and_align()`. A `sizeof` or a constant in the compiler would describe the machine it runs on, not the one that the program is for.
- **The runtime** has the constants of `lib/runtime/target_constants.hpp`, which the preprocessor picks for each system. A build can replace them, for example with `-DSLANG_CACHE_LINE_BYTES=128`. The size of a memory page is the exception: the same program may meet several on 64-bit ARM, so it asks the system.
- **Places that both know**, such as the fields in a coroutine's frame, are in `include/slang/runtime/coroutine_layout.h`. The runtime compares them with its own structs while it is compiled. They are for 64-bit systems so far.

Whatever gives out memory for values of a program takes a size and an alignment: `Arena.alloc` in `std`, and `slang_rt_mem_alloc`, `slang_rt_region_alloc`, `slang_rt_shared_new`, `slang_rt_chan_new`, `slang_rt_task_new` and `slang_rt_coro_alloc` in the runtime. A new container therefore cannot forget to say what its elements need. `tests/runtime/test_aligned_memory.cpp` and `tests/lang/types/wide_vectors.run.sl` try each of them.

## How values travel between functions

Functions of the language pass what LLVM can hold in registers directly, with one exception: a value that holds a vector wider than the registers of every processor of the system (128 bits on x86-64) goes through memory. LLVM picks the registers for such a vector by the features of the function it compiles, so a caller without AVX2 and a function with `@[target_feature("avx2")]` would look in different places. The rule depends only on the type, since a function value or a method of an interface is called without knowing what is behind it.

`lib/codegen/wide_vectors.cpp` applies it to the finished module, to every function and every call at once. Code that makes calls does not have to know about it. Where LLVM sees both sides, as after inlining, nothing of it is left.

C functions follow the rules of C instead. For structs by value those are different on every system: two `float`s share one register on x86-64 and take two on 64-bit ARM, a struct over 16 bytes is copied onto the stack or passed as an address, and a large result is written to an address that comes before the parameters. `lib/codegen/c_signatures.cpp` has the rules of System V for x86-64 and of AAPCS64, and applies them to the finished module too. An enum or a union by value counts as a struct of its tag and the words of its contents. Both steps share `lib/codegen/signature_change.cpp`, which takes values apart and puts them together again; a new system needs a new rule, not new code for calls.

## Modularity Principles

- **One file, one subject**: keep cohesive data and behavior together; split along real subsystem boundaries rather than arbitrary line counts.
- **Narrow headers**: include only what a header needs to be complete, forward-declare the rest (`ast/fwd.hpp`, `hir/fwd.hpp`, forward-declared `diag::Code`), and keep fast-changing headers out of shared includes.
- **Composition over god-classes**: large passes decompose state and behavior into focused internal parts:
  - `lib/sema/`: `AnalyzerState` is composed of 6 subject state headers (`state_{body,consts,decls,diag,sigs,types}.hpp`), and `ModuleAnalyzer` delegates to narrow part classes (`Bounds`, `Builtins`, `Calls`, `Constants`, `FormatSpecs`, `Generics`, `Literals`, `OutsideMethods`, `Patterns`, `ZeroValues`) alongside `BorrowPass`, `OwnershipPass`, and `TypeChecker`.
  - `lib/codegen/`: `EmitterState` is composed of 5 subject state headers (`state_{debug,decls,fn,layout,llvm}.hpp`), and `IrEmitter` delegates to narrow part classes (`CallEmitter`, `CleanupEmitter`, `Comparison`, `Coroutines`, `Formatting`, `Hashing`, `PackedEmitter`, `Relocation`).
  - `std/`: structs keep required lifecycle methods (`new`, `drop`, `relocate`) inside the struct body and define other methods outside (`fun Type.method(...)`).
- **Advisory inspection**: `scripts/rebuild_cost.py` reports header rebuild fanout and `scripts/check_code_shape.py` highlights unusually large files or blocks during audits.
