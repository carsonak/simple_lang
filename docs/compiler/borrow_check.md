# The borrow check

The borrow check makes sure that no reference is used after what it points to has changed or ended. It looks at one function at a time, after names, types, and moves have been checked. This page says what it tracks, what each construct uses and ends, and what it takes for granted from other parts of the compiler. The rules as a user sees them are in [Control flow and ownership](../reference/control_flow_and_ownership.md).

## What it tracks

A **loan** is one reference that a value may hold: what it points into, which part of that, and whether it may change it. Every variable and temporary has a set of loans. The check follows the statements in the order in which they run and keeps these sets for each point; where paths meet, the sets are joined.

A loan **ends** when its target is changed, moved, destroyed, or lent as `*mut` again, and a `*mut` loan also ends when its target is only read. Ending a loan is no error. Using a value that holds an ended loan is one: `S0041` when the target is gone, and `S0042` when it changed or was used elsewhere.

A loan points into one of these:

| Kind | Target | It ends |
| --- | --- | --- |
| `Local` | A variable | With its block |
| `Temp` | A temporary with a destructor | With its statement, or with the variable that was made to point at it |
| `Frame` | A temporary without one | With the function, or with the round of the loop |
| `Region` | Memory of a region block | With that block |
| `Outside` | What a parameter refers to | Not in this function |

`OneCoroutine` and `Destructor` are no references. They remember something about a value that its type no longer tells, once it is inside a closure or an `Any`.

## What each construct uses and ends

A new kind of expression or statement needs a row here, and a program for each cell in `tests/lang/references/`. An empty cell is a promise that nothing happens.

| Construct | Uses | Ends or stores |
| --- | --- | --- |
| Reading a variable or part | The loans of the value | `*mut` loans on that part |
| `x = v` | `v`; what the destructor of the old value uses | Every loan on `x`; `x` then holds the loans of `v` |
| `p.f = v`, `x[i] = v` | `v` | Loans on what was in that place; the place holds those of `v` as well as its old ones |
| `move x` | `x` | Every loan on `x` |
| `x.&` and `x[a..b]` | The way to `x` | `*mut` loans on `x` |
| `x.&mut` | The way to `x` | Every other loan on `x` |
| A call | All arguments together | What it lends as `*mut`. Whatever that can hold may then hold every reference passed beside it |
| A closure | The captures, together as in a call | Holds the loans of what it captures |
| `cor f(…)` | The arguments, until `wait` | Ending one of their loans before that is `S0043` |
| A send, also in `select` | The value | Nothing; the value may only refer to constants |
| `a and b`, `a or b` | `a`, then perhaps `b` | Joins the paths with and without `b` |
| A condition | The condition | Its temporaries, before the block runs |
| The end of a statement | What the destructors of its temporaries use | Its temporaries |
| `var p = make().&` | | The temporary stays until the end of `p` |
| The end of a block | What the destructors of its variables use, last declared first | Its variables |
| `break`, `continue`, `yield` | The value of `yield` | The variables of every block it leaves; the `finally` of every loop it leaves runs in between |
| `return`, `?` | The returned value | The same, for the whole function |
| A round of a loop | | Its variables and temporaries. The body is checked again until the sets no longer grow |

## Calls

At a call only the signature counts, never the body. A returned reference may therefore point into any argument whose type allows it, and a `*mut` argument that can hold references may keep any reference that was passed beside it. This keeps errors where the mistake is: a change inside a function cannot break its callers.

## What it takes for granted

- **The generated code destroys values where this table says.** `lib/codegen/cleanup.*` decides that, and both must change together.
- **Moves are already checked.** The ownership pass has rejected uses of moved values and has marked which variables need a destructor.
- **Unsafe functions keep the promise of their signature.** A function marked `@[unsafe]`, and one written in C, must not keep or return a reference that its signature does not show.
- **Shared values cannot be changed through `*T`** other than with types made for it: `Cell`, `RefCell`, `Mutex`, `RwLock`, and `Atomic`.

## Aliasing and capture assumptions in codegen

The borrow check's guarantees let codegen emit LLVM aliasing and non-capture attributes that eliminate redundant reloads across loops and calls:

- **`noalias` and `readonly` on pointer parameters** (`lib/codegen/param_attributes.cpp`): every `*mut T` parameter gets LLVM `noalias`, and every `*T` parameter whose pointee contains no `@[cell]` type (`type_holds_cell`) gets both `noalias` and `readonly`. A `@[cell]` type (`Cell`, `RefCell`, `Mutex`, `RwLock`, `Atomic`, or any aggregate containing one) may be mutated through `*T`, so `*T` parameters reaching one omit `readonly` and `noalias`.
- **Automatic `captures(none)`** (`lib/hir/param_captures.cpp`): a greatest-fixed-point HIR pass computes, for each function, which thin `*T` / `*mut T` parameters cannot escape (neither returned, stored, cast to `RawPtr`, passed to an `extern`, indirect, interface, or suspending call, nor captured by a closure or `cor` spawn). Safe `*mut T` to `*T` coercions are unwrapped; anything else conservatively drops `captures(none)`. The resulting bitmask is persisted in `.slmod` summaries and applied to LLVM parameters (and to argument 0 of generated `__slang_drop_glue_*` functions when all value-field destructors are non-capturing). There is no user `@[nocapture]` directive: the compiler derives non-capture automatically so users cannot misannotate an escaping pointer.
- **Coroutine loop chunk outlining** (`lib/codegen/coro_loop_outline.cpp`): at `-O1` and above, presplit coroutine variables live on the heap frame (`llvm.coro.begin`), which normally looks like an escaped pointer and prevents LLVM from proving that a local container does not alias its own heap buffer. The pass outlines outermost yield-free memory-writing loops into `noinline` plain helpers, marks proven disjoint non-cell non-escaping allocas and coroutine pointer parameters as `noalias` (and `readonly` for non-cell `*T`), and sinks `CodeExtractor` output-parameter stores from the loop body to the helper's `ret` exits. Because `noinline` keeps the helper intact through ThinLTO, inlined `std` container operations keep full `noalias` and auto-vectorization without weakening the language's aliasing rules.

## What it refuses although it would be safe

- All values made in one region block share one loan on that block.
- A container has one loan for all its elements, so two references to different elements, one of them `*mut`, are refused.
- The time to check doubles with each loop inside another. Code written by people does not come near the depth where this is noticeable, which is about 20.

## Testing

`tests/lang/references/` and `tests/lang/ownership/` have a rejected and an accepted program for each rule. The fuzzer `fuzz_references` writes random programs that the compiler accepts and runs them with AddressSanitizer: an accepted program that uses freed memory is a hole in this check.
