# `simple_lang` Compiler Architecture & Tooling

Compiler documentation is organized by topic under `docs/compiler/`:

- [Architecture & layout](compiler/layout.md) — subsystem dependency graph, repository layout, and modularity principles.
- [Command-line interface](compiler/cli.md) — `slangc` commands, options, streams, and exit status conventions.
- [C++ coding style](compiler/coding_style.md) — which rules of LLVM and Google the code follows, and the tools that check them.
- [Building, checks & separate compilation](compiler/building_and_checks.md) — compilers, sanitizers, benchmarks, Doxygen, build cache, and REPL.
- [The concurrency runtime](compiler/concurrency_runtime.md) — tasks, workers, waiting and cancelling, and the rules that changes must keep.
