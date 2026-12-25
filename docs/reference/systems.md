# Language Reference: Systems & Processors

## 9. Systems & Processors

`slangc` makes programs for the system that it runs on, and for one of the systems below with `--target=<triple>`. `slangc check --target=<triple>` looks for errors as on that system, without its runtime or a linker.

- **Levels.** The tests run on a *tested* system with every change. For a *checked* one, tests look at the code that is made for it, but its programs are not run. For an *untried* one, LLVM can make code, and nobody has looked: `slangc` says so with a warning, or an error with `--deny-warnings`. Every system that is not in the table is untried, among them macOS and Windows.

| System | Level | Address |
| --- | --- | --- |
| `x86_64-linux-gnu` | tested | 64 bits |
| `aarch64-linux-gnu` | tested | 64 bits |
| `riscv64-linux-gnu` | untried | 64 bits |
| `powerpc64le-linux-gnu` | untried | 64 bits |
| `s390x-linux-gnu` | untried | 64 bits |

- **32-bit systems** are refused so far.
- **The runtime exists for Linux only.** For other systems there are the text outputs and `--emit=obj`.
- **Processors.** A program runs on every processor of its architecture, unless `--target-cpu=<name>` asks for more. The names are LLVM's, and `native` is the processor of this machine. `run` and `test` use `native` unless `slang.toml` or the command line names another.
- **`std.c`** has C's integer types with the widths of the system, such as `c.Long`, for the declarations of C functions.
- **`std.target`** tells a program what it is compiled for: `POINTER_BITS`, `VECTOR_BYTES`, `CACHE_LINE_BYTES`, `IS_LITTLE_ENDIAN`. They are constants, so the branch of an `if` that does not apply costs nothing.
- **`target_has("...")`** asks for a feature of the processor, see [`@[target_feature]`](types_and_structs.md).
