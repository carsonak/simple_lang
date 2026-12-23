# First program

Put this in a file named `hello.sl`:

```slang run
fun main() {
    println("Hello!");
}
```

```text output
Hello!
```

and run it:

```text
slangc run hello.sl
```

A program starts in `main`. `println` prints a line; it is always there, without an import. Every statement ends with a semicolon.

## Reading an argument

```slang run
import std.env;

/// Greets whoever is named on the command line.
fun main() {
    const name = env.arg(1).unwrap_or("world");
    println(f"Hello, {name}!");
}
```

```text output
Hello, world!
```

`slangc run hello.sl -- Ada` prints `Hello, Ada!`. Three things are new:

- `import std.env;` makes the module `env` of the standard library known in this file.
- There may be no argument, and the type says so: `env.arg(1)` gives an [`Option`](errors.md), and `unwrap_or` says what to take when it is empty.
- `f"..."` is a format string. What stands between `{` and `}` is computed and put into the text.

`//` starts a comment. `///` starts one that documents what follows it.

## When something is wrong

```slang reject=S0010
fun main() {
    const count: i64 = "three";
    println(f"{count}");
}
```

The compiler names the place and the mistake, and gives the kind of mistake a code. Here it is `S0010`, "mismatched types". `slangc explain S0010` shows what the code means, what usually causes it, and how to fix it. The same pages are in the [list of errors](../errors/index.md).

A misspelt name gets a suggestion: `did you mean 'count'?`.

Some programs are valid but probably not what was meant, for example one with a variable that is never used. These get a **warning**, with a code that starts with `W`, once there are no errors left. The program still runs; `--deny-warnings` makes a warning fail the build, as for a project's checks before a merge.

Most mistakes are found before the program runs: wrong types, forgotten cases, unused errors, and memory that is used after it was freed. What can only be seen while it runs, such as an index outside of an array, [stops the program](errors.md#stopping-the-program) with a message.

## The commands

| Command | Does |
| --- | --- |
| `slangc run f.sl` | runs a program |
| `slangc check f.sl` | only looks for mistakes |
| `slangc build f.sl -O3 -o f` | makes a fast executable |
| `slangc test` | runs the [tests](modules.md#tests) of a project |
| `slangc explain S0010` | explains an error |

`run` and builds without `-O` check more while the program runs, for example that [numbers fit their type](values_and_types.md#integers). `-O1` to `-O3` make it fast.

A build runs on any x86-64 processor. `--target-cpu=native` makes it use everything the processor it is built on has, such as wider vector registers, so it may not run on older ones; `--target-cpu=x86-64-v3` and other names LLVM knows pick a level in between. `run` and `test` use the processor they run on, unless `slang.toml` or the command line names one (see [Profiles and build settings](modules.md#profiles-and-build-settings)).

`--target=<triple>` makes code for another 64-bit system, such as `aarch64-linux-gnu`, `aarch64-apple-macos` or `x86_64-pc-windows-msvc`. Only `build` can do that, and the processor names are those of the other architecture. See [Programs for other systems](first_program.md#programs-for-other-systems).

## Programs for other systems

`slangc` can make a program for 64-bit ARM on an ordinary PC, or the other way round. Such a program needs two things from the other system besides its own code:

1. **The runtime**, a library that every simple_lang program contains. Build simple_lang on the other system and copy `libslang_rt.a` and `libslang_bigint.a` into a directory with the name of that system.
2. **A linker and that system's C library**, which Linux distributions offer as a cross compiler. On Ubuntu, the package `g++-aarch64-linux-gnu` has both for ARM.

```console
$ ls runtimes/aarch64-linux-gnu
libslang_bigint.a  libslang_rt.a
$ SLANG_LIB_DIR=runtimes slangc build hello.sl --target=aarch64-linux-gnu --linker=aarch64-linux-gnu-g++ -o hello
```

`SLANG_LIB_DIR` names the directory above. Without `--linker`, `slangc` uses `clang++`, which links for every system whose C library is installed. When something is missing, the error says what it is and where it belongs.

To link the program yourself, on the other system for example, write `--emit=obj` and pass `module.o` and the two libraries to a C++ compiler.
