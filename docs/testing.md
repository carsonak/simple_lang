# How simple_lang is tested

Far more programs are invalid than valid. Every bug, unclear rule, or construct that has to be rejected gets a test in the same change, so it cannot come back. A fix starts from a test that fails without it, and a rule is tested with a program that it accepts and the nearest one that it rejects.

`mise run verify` runs every check on this page except long fuzzing, and must pass before a change is merged. `QUICK=1 mise run verify` is for use while working, and `mise run ci` runs the [short checks](compiler/building_and_checks.md#compilers-and-checks), which GitHub runs too. GitHub runs the tests on 64-bit ARM as well. x86-64 keeps nearly all memory accesses of a thread in order, so a wrong memory order in the runtime can only show on ARM. `gh workflow run full.yml` starts the full checks there, on both.

## Where a test goes

| What is tested | Where | Why there |
| --- | --- | --- |
| A rule of the language: accepted, rejected, trapping, output | `tests/lang/**.sl` | one program in each file, readable without knowing C++ |
| What `std` does, and your own programs | `*_test.sl` beside the code | part of the same module, so it reaches private names |
| Threads of the runtime that wait for each other | `tests/runtime/simulator` (Catch2) | a simulator tries the orderings, and repeats the one that failed |
| The parts of the compiler and the runtime | `tests/**.cpp` (Catch2) | a broken compiler must not be able to pass its own tests |
| Generated code | `tests/lang/**.ir.sl` | lost speed shows nowhere else |
| Programs nobody thought of | `tests/fuzz` | |
| Speed | `benchmarks/kernels` | |

Tests compare the code of a message (`S0041`, `RT0010`), its line, and the exit status. They never compare its wording, so messages can be improved freely.

## Functions of the runtime

Compiled programs meet the runtime (`slang_rt_*`) only in the linker, which does not notice a wrong signature. So each signature is written once, in `include/slang/runtime/*.h`, and `lib/codegen/runtime_functions.def` lists the names. The code generator and the JIT take the rest from the headers. What `std` declares with `extern "C"` is compared with that table whenever a program is compiled, and `tests/codegen/test_runtime_functions.cpp` does it for all of `std`.

To add a function, declare it in a header and add its name to the list.

LLVM has one type for all pointers, so none of this notices a pointer to the wrong struct, two arguments of the same type in the wrong order, signed taken for unsigned, or memory that the wrong side frees. Tests with `--asan` and `--race` are the check for those.

## Language tests

`tests/lang` holds one program in each file. `slang_lang_tests` (`mise run test:lang`) starts `slangc` for each, with a time limit, so a crash or a hang of the compiler is one failed test. An example:

```slang reject=S0041
//@ rule: ref.outlive
fun f() -> *i64 {
    var x = 1;
    return x.&;  //~ S0041
}
```

The name says what must happen:

| Name | Must |
| --- | --- |
| `x.ok.sl` | compile without an error or a warning, and with a `main` also run to its end and exit with `//@ exit: n` (0 without it); what it prints is not compared |
| `x.reject.sl` | give exactly the codes marked `//~ S0041`, on exactly those lines (`//~^` means the line above) |
| `x.trap.sl` | stop with the code in `//@ trap: RT0010` |
| `x.run.sl` | run, print what is in `x.out`, and exit with `//@ exit: n` (0 without it) |
| `x.ir.sl` | have LLVM IR that satisfies its `// CHECK` lines |
| a directory with `slang.toml` | the same for a program of several modules |

- `.run` and `.trap` run twice, in the compiler's process and as an executable built with `-O3`, and must behave the same. The executable of a `.trap` is built with `--overflow-checks`; that of a `.run` is not, so a `.run` that relies on either way shows it.
- Beside every rejected or trapping program stands the nearest one that works: the names are equal up to the first dot.
- Header lines are `//@ rule: id`, `args`, `stdin`, `flags`, `exit`, `trap`, `timeout` (120 seconds without it, which leaves room for a machine that is busy; set it only where a program needs longer), `matrix`, and `processor` (both below).
- A process that reaches the time limit fails the test at once. It is never started again to see whether it passes then.
- `SLANG_BLESS=1` rewrites the `.out` files. Expected codes are only changed by hand.
- One mistake should give one error. An error that is not marked fails the test.

To run some of them, name a file or a directory: `mise run test:lang tests/lang/types`.

### Programs for one processor

A program about the instructions of one processor says so with `//@ processor: x86_64` or `//@ processor: aarch64`. On a machine with another one it is compiled for its own with `--target`, but not run. Any other program has to do the same everywhere.

### Programs with coroutines

A program with coroutines must do the same whatever the scheduler does. Header lines name the settings that a `.run` or `.trap` runs with, after its two usual runs:

```text
//@ matrix: workers=1
//@ matrix: workers=2,4,64 monitor=on,off
```

Each line stands for every combination of its values, and lines add up. This program runs with one worker, then with 2, 4 and 64 workers, with the monitor and without it.

| Key | Values | Without it |
| --- | --- | --- |
| `workers` | numbers of workers (`SLANG_WORKERS`) | one for each core |
| `monitor` | `on`, `off` (`SLANG_NO_MONITOR=1`) | `on` |
| `seed` | seeds for the order in which tasks run (`SLANG_SCHED_SEED`) | no seed |
| `level` | levels to build with, `0` to `3`; `-O` in `flags`, `--asan` and `--race` come first | `0,3` |

- The program is built once for each level, so a further setting costs one run of it.
- The report names each setting that fails, in the words of the header: `built with -O3, workers=2 monitor=off: ended with signal 11`. After a time limit the remaining settings are not tried.
- A coroutine that computes without ever waiting keeps its worker until the monitor steps in. A program that needs another task to run meanwhile has `workers=1` only with the monitor on, as above.
- The output must not depend on timing. Wait until something has happened, never for a time that should be enough.

`mise run test:concurrency` is the quick check while working on coroutines: `tests/lang/coroutines` with its matrix, with `--asan` and with `--race`, and the simulator of the scheduler. It takes paths as `test:lang` does. `slang_lang_tests --rounds=20 tests/lang/coroutines` runs each setting 20 times, for what goes wrong only now and then; the full checks do so with the optimised build and more threads than cores.

## Codes, rules, and pages

A rule in `docs/` has an id in a comment, `<!-- rule: ref.outlive -->`, which its tests name; `accept-only` follows the id when no program can break the rule. Every code has a page in `docs/errors`; `slangc explain` prints it. A test compares all of these with the sources and reports what is missing. Known gaps are listed in `tests/lang/known_gaps.txt`, and an entry that is no longer a gap also fails the test.

The page of a code has these parts, in this order:

1. The title, as in `codes.def`, and what the code means.
2. `## Message`: the messages that the code comes with, exactly as printed, in a block marked `text message`, one per line. A part that changes, such as a name or a type, is written as a hole with a word for it: `'{name}' is never used`. The failing examples of the page must print one of these messages.
3. `## Cause`: what usually leads to it, with an example that fails. For a code that only tests can stop with, this is a test with `@[traps("RT0027")]` in a block marked `slang test`.
4. `## Fix`: what to do, with an example that works, or several when there are several ways.
5. `Rule:` with a link to each rule that it belongs to. The text of the link is the id of the rule. Only a page whose example is marked `ignore=`, because no program can show the code yet, may lack it.

[SUMMARY.md](SUMMARY.md) is the table of contents, in the form that mdBook reads. The test also fails when a page is missing in it, when a link leads to no file or heading, and when the [list of errors](errors/index.md) is out of date. `SLANG_BLESS=1 ctest --preset debug -R "book is whole"` writes that list and its part of the table of contents from `codes.def`.

## What changes from run to run

A run of a test is decided by its configuration: the test itself, its inputs, the order, and the timing. The same configuration finds nothing the second time, so none is run twice, and a failure is of little help when its configuration cannot be brought back. So each run of `mise run verify` and `mise run ci` tries something new, and says how to get it back:

- **The key.** Each run takes a new number, prints it first, and keeps it in `build/verify/key.log`. Everything random starts from it: the programs of the fuzzers, the random orderings of the simulator, the `seed=` settings of `tests/lang`, the numbers of `test_rounding`, and the order in which CTest starts the tests. `SLANG_TEST_KEY=<n> mise run verify` repeats a run, and after a failure the script prints the command for one test. The builds with GCC and with optimisation add a fixed number to it, so they try other programs. Without a key, as in `ctest --preset debug`, it is 0, and tests do the same each time.
- **Repeats.** The key does not decide the timing: in which order the system runs threads, and how long that takes. Tests that depend on it have another configuration each time, even with the same key, so only they run three times, all with the same key. The second and third time are the part `timing`, in which there are twice as many tests at once as cores, since some mistakes only show on a busy machine. `QUICK=1` leaves the repeats out.

A key that has failed becomes a test of its own: the reduced program goes to `tests/lang`, the ordering that the simulator prints into a scenario. The next run has another key and would not find it again.

What to keep in mind for a new test:

- Take random numbers from `slang::test_support::test_key()` (`tests/support/test_key.hpp`), not from the clock or `std::random_device`.
- Give a Catch2 test with real threads the tag `[timing]`. `lang.coroutines`, `std.tests` and the tests of `--race` have this label in CMake, and the fuzzers have `random`. `ctest --preset debug -L '^timing$' --repeat until-fail:20` looks for a mistake that shows only sometimes.
- Time limits, addresses of objects, and files or variables that two tests share also differ between runs, and no key brings them back. A test should wait for an event instead of a time, never depend on the order of addresses, and use a directory of its own.
- The simulator also goes through the orderings one after the other, which finds the same each time. One build in a run is enough for that; the others set `SLANG_SIM_RANDOM_ONLY=1`.

## Examples in documents

`slang_lang_tests --examples <paths>` compiles every block marked `slang` of Markdown files and of the `///` comments of `.sl` files. A mark after the language says what must happen: `reject=S0041`, `run`, `trap=RT0010`, `exit=1` (accepted, and its `main` ends with this status), `test` (given to `slangc test`), `file=shapes/area.sl` (a file of the next example, which is then the `main.sl` of a project), or `ignore=reason`. A block marked `text output` after it is the expected output.

## Tests written in simple_lang

`slangc test std` runs the tests of the standard library: functions marked `@[test]` in files named `*_test.sl`. `@[traps("RT0010")]` says that a test must stop with this code. Each test runs in its own process, so one that traps does not end the others. `check` records a failure and goes on, `--fail-fast` stops at the first failed test, and `std.testing` has a directory for files that a test makes. The [guide](guide/modules.md#tests) shows how to write such tests, with tables of cases, preparation, and cleaning up.

## Freed memory and data races

Ordinary code cannot use freed memory or race, because the compiler rejects it. Mistakes are possible in `@[unsafe]` functions, in `std`, in the runtime, and in the compiler's own checks. `slangc build` and `slangc test` therefore take `--asan` (freed memory and bounds) and `--race` (data races). `slang_lang_tests` takes the same flags, and `mise run verify` uses both on the language tests, the examples, and `std`.

## Other systems

Whoever runs the tests has one kind of machine, but some mistakes only show on others. These find a part of them:

- `test_portability` reads the sources. Code may only ask for the architecture in a few files, and the functions that compiled programs call have the same types on every system.
- `test_targets` compiles programs of `tests/lang` for ARM, RISC-V, s390x and 32-bit systems and lets LLVM verify them. With Clang it also compares how the runtime's C functions are declared with what Clang makes of their headers, for every architecture that is planned for. A new architecture is added to the list in `test_clang_signatures.cpp`.
- The part `portable` of `mise run verify` tests the runtime's memory with a `malloc` that aligns to 8 bytes only, and type-checks the runtime as 32-bit code. The second needs `libc6-dev-i386` and `lib32stdc++-15-dev` and is skipped without them.

## LLVM with assertions enabled

System packages of LLVM 21 ship with assertions disabled. To verify coroutine lowering, loop checks, and optimization passes against LLVM's own internal assertions, run `mise run llvm:assertions` to fetch, checksum-verify, and build pinned LLVM 21.1.8 into `build/llvm-assertions` (or `$SLANG_LLVM_ASSERTIONS_DIR`), then configure and test with `cmake --preset debug-llvm-assertions`. `mise run doctor` reports whether this optional build is present.

## Generated programs and fuzzing

`tests/fuzz` checks programs that nobody wrote, in four ways:

- `programs`: a generator makes valid programs, which must be accepted, print the same at `-O0` and `-O3`, and run clean with `--asan`. A change that adds a feature to the language should add it to `generator.cpp`; nothing checks that yet, and `finally`, `select`, closures with captures in tasks, and numbers over 128 bits are still missing.
- `references`: a generator writes statements that make, store, and use references, pass them through containers and closures, and change what they point to. It keeps those that the compiler accepts. The program must then not touch freed memory (`--asan`), and print the same at `-O0` and `-O3`; stopping with the same `RTxxxx` is fine. A finding here is a hole in the checks of references. The tables in `references.cpp` list the statements; `slang_fuzz_replay references --random=500 --unused` names those that never came up.
- `rejected`: one known mistake, such as a use after `move`, is put into a program of the first generator, at any statement and inside up to four constructs (a closure in a loop of a generic function). The compiler must report the right code on the right line and nothing else, and accept the program without the mistake. A change that adds a rule adds a way to break it to `mistakes.cpp`.
- `frontend`: the tokens of programs from `tests/lang` are changed. The compiler may reject the result, but must not crash, hang, take memory without end, or make invalid IR. An error that comes first after sema is a failure. The replay also counts which stage rejected how many.

The ordinary suite checks the stored inputs and a few random ones in parallel shards with `slang_fuzz_replay` (`--seed`, `--random`, `--shard=K/N`), which needs no fuzzer and names the `--seed` that fails. The key of a run (see "What changes from run to run" above) is added to the seeds, so that each run checks new programs, which can be repeated. `mise run fuzz frontend 300` searches with libFuzzer, guided by the code that each input reaches. The reduced input of a bug found this way becomes a test in `tests/lang`, or in `tests/fuzz/corpus` when it shows no rule.

Functions with few possible inputs are tested with all of them, such as arithmetic on every pair of `i8` values and decoding of short UTF-8 sequences.

## Speed

The [kernels](../benchmarks/kernels/README.md) are small programs written in simple_lang, Go, Rust, and Python.

- `mise run bench:count` counts the instructions of the simple_lang versions. Counts repeat and times do not, so a loss of a few percent shows. More than 3% above the stored counts fails `mise run verify`.
- `mise run bench:compare` measures time and memory against Go and Rust on an idle machine.
