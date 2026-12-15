# `simple_lang` Consolidated Language Specification

> [!NOTE]
> This document defines the consolidated design of `simple_lang`. Sections marked **Implemented Today** correspond directly to the verified C++23 core (`slang::bigint`, `slang::source`, `slang::lexer`, `slang::diag`, `slang::support`, `slang::driver`, and `slang::codegen`); subsequent sections lock down the syntax and semantics for the parser, type checker, region/coroutine runtime, and LLVM lowering passes.

---

## 1. Design Philosophy

`simple_lang` aims to feel like a **faster, deterministic Go** without stop-the-world garbage collection barriers:

- **No Tracing GC**: Zero write barriers, zero GC safepoint pauses on LLVM IR, and full optimization freedom (`noalias`, `dereferenceable`, SROA, vectorization).
- **Predictable Safety**: Isolated-by-default value semantics, compiler-checked exclusive/shared `Region` arenas with generational fat pointers, deterministic `Drop`-driven scopes, and call-site stackless coroutines (`cor`).
- **Bootstrap-First Simplicity**: An unambiguous LL(1)/Pratt grammar ([simple_lang.g4](simple_lang.g4)), required semicolons on statements, explicit `Option![T]`/`Result![T, E]` error values (zero C++/Go exceptions), and a small compiler surface suitable for self-hosting.

---

## 2. Lexical Structure (Implemented Today)

- **Comments & Doc Comments**:
  - Line comments begin with `//` and terminate at `\n`, `\r\n`, or `EOF`. Lines beginning with `///` (not `////`) are preserved as `DocCommentLine` tokens.
  - Block comments use `/* ... */` and **nest arbitrarily** (`/* outer /* inner */ */`). Comments beginning with `/**` (not `/***/`) are preserved as `DocCommentBlock` tokens while retaining full nesting. Unclosed block comments report a structured `L0001` diagnostic anchored to the opening `/*`.
- **Identifiers & Keywords**:
  - Identifiers match `[A-Za-z_][A-Za-z0-9_]*`.
  - Reserved keywords (34): `and`, `as`, `break`, `const`, `continue`, `cor`, `elif`, `else`, `enum`, `false`, `finally`, `for`, `fun`, `if`, `import`, `interface`, `match`, `move`, `mut`, `not`, `or`, `packed`, `pub`, `region`, `return`, `self`, `Self`, `struct`, `then`, `true`, `type`, `var`, `wait`, `yield`.
  - Note: `let`, `in`, `exit`, `while`, and `fn` are ordinary identifiers (not keywords).
- **Untyped Integer Literals & Radices `2..62`**:
  - Unprefixed numbers default to **base 10**.
  - Supported literal prefixes (case-insensitive prefix letters):
    - `0b` / `0B`: binary (base 2, digits `0..1`)
    - `0o` / `0O`: octal (base 8, digits `0..7`)
    - `0x` / `0X`: hexadecimal (base 16, digits `0..9`, `A..F`, `a..f`)
    - `0z` / `0Z`: base 62 (digits `[0-9A-Za-z]`, where `0..9` = `0..9`, `A..Z` = `10..35`, `a..z` = `36..61`)
  - Explicit multi-base `BigInt::parse_radix(text, radix)` supports `2..62`:
    - Bases `11..36` strictly use `[0-9A-Z]` (uppercase alphabet only).
    - Bases `37..62` extend the digit set with lowercase `[a-z]` for `36..61`.
  - Single `_` separators are valid between digits (`1_000_000`, `0xFF_00`); leading, trailing, or consecutive `__` separators are rejected.
  - All integer literals are **untyped arbitrary-precision integers** (no `n` suffix, avoiding any conflict with base-62 digits): they coerce to contextual types (`i1..i65535`, `u1..u65535`, `isize`, `usize`, `bigint`, `f32`/`f64`) with compile-time bounds checking, default to `i64` when unannotated, and automatically promote to `bigint` if their value exceeds `i64` range.
- **Floating-Point Literals**:
  - Decimal floats support fractional parts and/or scientific exponents with `_` digit separators: `3.14`, `1_000.5e-3`, `1e10`, `2_5E+3`.
  - A `.` after digits only begins a fractional part when immediately followed by a digit, so method calls such as `123.abs()` remain unambiguous.
- **Characters, Strings, Raw Strings & Format Strings**:
  - Single-quoted `char` literals (`'a'`, `'\n'`, `'\x7F'`, `'\u{1F600}'`) represent a single validated Unicode scalar value (`0..0x10FFFF`, excluding UTF-16 surrogates).
  - Double-quoted strings `"..."` support escape sequences for double-quote, single-quote, backslash (`\\`), newline (`\n`), tab (`\t`), carriage return (`\r`), NUL (`\0`), hex byte (`\xNN`), and Unicode scalar (`\u{H...}`, 1–6 hex digits encoded as UTF-8).
  - A `str` is always UTF-8, so a literal whose escapes spell other bytes is an error (`S0040`). Byte strings `b"..."` have the same escapes, hold any bytes, and are `[]u8`.
  - Raw strings `r"..."` and hash-delimited `r#"..."#` (any matching count of `#`) disable escape processing.
  - Format strings `f"..."` support arbitrary interpolated expressions inside `{...}`, literal braces via `{{` and `}}`, nested strings/format strings, and optional `:spec` format specifiers (e.g., `f"val={x + 1:x}, b62={n:z}, pi={p:.2f}"`).
- **Operators & Punctuation**:
  - `<-` is lexed as a single `LeftArrow` token (used for `for item <- items` range loops and channel operations `ch <- val`; write `a < -b` with a space for comparison against a negated operand).
  - `**` / `**=` denote exponentiation; `^` / `^=` denote bitwise XOR.

---

## 3. Bindings, Types & Structs

### Bindings & Safe Zero-Initialization
- `const x = 10;` declares an **immutable** binding (with optional explicit type `const x: i32 = 10;`). When initialized by a compile-time constant expression it is compile-time folded (and usable in type positions such as `[MAX_SIZE]u8`); module-level `const` declarations require compile-time constant initializers. A module-level `const` may also be an array of numbers, `bool`, `char`, or `str`, written as a list or as `[value; length]` (`const SBOX: [256]u8 = [...];`). It is stored once in read-only memory: indexing and slicing it copy nothing, and `var t = SBOX;` makes a copy that can change.
- `var count = 0;` declares a **mutable** binding (never-reassigned `var`s optimize identically to `const` under SSA).
- **Immutable means all of it**: fields and elements of a `const`, a parameter, or a pattern binding cannot be assigned or borrowed with `.&mut`, and nothing can be changed through a `*T` or a `[]T` (`S0005`). Take a `var`, a `*mut T`, or a `[]mut T`.
- **Types never convert silently**: an initializer, assignment, argument, field, or sent value must have the declared type (`S0010`). The exceptions lose nothing: number literals take the type they are used as, `*mut T` is usable as `*T`, `[]mut T` as `[]T`, `[N]T` as `[]T` (or as `[]mut T` if the array can be changed), and any member as its `Union![...]` or `Any`.
- `_ = expr;` evaluates `expr` and destroys the result at once.
- **Safe Zero-Initialization**: An uninitialized typed declaration (`var v: Vec![i64];`, `var n: i64;`) invokes `T.new()` if a zero-arg constructor exists, or zero-initializes plain data (primitives, slices, arrays, tuples, and structs with zero-initializable fields). Uninitialized non-null pointers (`*T`, `*mut T`) or resource handles without a 0-arg `new()` are rejected at compile time (`S0020`).
- **Arrays**: `[a, b, c]` lists the elements and `[value; length]` repeats one value that can be copied, with a length known at compile time (`[0 as u8; 4096]`).
- **One name once**: two fields, variants, parameters, or bindings of the same scope cannot share a name (`S0001`). A binding in an inner block may shadow one outside it.
- **Tuple Destructuring**: `const (q, r) = divmod(17, 5);` unpacks tuple values directly into bindings.

### Primitive & Arbitrary Bit-Width Types
- **Signed/Unsigned Integers**: Zig-style `i1..i65535` and `u1..u65535` lowering directly to LLVM `iN` types (for example, `i24`, `u12`, `i64`), plus pointer-sized `isize` and `usize`.
- **Arbitrary-Precision Numbers**: `bigint` (exact arbitrary-precision integer with truncated-toward-zero `/` and `%` matching fixed-width `sdiv`/`srem`), `bigrat` (exact reduced rational $p/q$), and `bigfloat` (configurable-precision floating-point with `sqrt`, `exp`, `ln`, `log2`, `log10`, `log`).
- **Floats, Chars & Text**: `f32`, `f64`, `bool`, Unicode scalar `char` (`i32`), UTF-8 `str` slice. A `str` only looks at text; `String` owns it.
- **`String`**: built in, growable, always UTF-8. `String()` is empty and `String(s)` copies a `str`. It has `push_str`, `push_char`, `clear`, `as_str`, `len`, and `as_bytes`, and is lent wherever a `str` is expected, including comparisons and `match`. It moves like other owned values, and is destroyed with its block.
- **Compound Prefix Types**:
  - Immutable pointer: `*T`, mutable pointer: `*mut T`
  - Slice: `[]T` (elements can only be read) and `[]mut T`, fixed-size array: `[N]T`. A slice of an array, `a[1..3]`, is `[]mut T` if the array can be changed.
  - Tuple: `(A, B)` (and unit `()`), positional `.0`/`.1`
  - Function type: `fun(A, B) -> R`

### Structs & Interfaces (No Class Hierarchy)
- Structs store data fields and explicit-`self` methods; **there is no inheritance, `virtual` class tree, `|>`, or UFCS**:

```text
struct Vec2 {
    x: f64;
    y: f64;

    fun norm_sq(self: *Self) -> f64 {
        return self.x * self.x + self.y * self.y;
    }
}
```
- Struct construction uses `Type.{ field: val }`, context-inferred `.{ field: val }`, or constructor calls `Type(args...)` / `Type![T](args...)` invoking `fun new(...) -> Self` (with optional default parameter values).
- Enums take methods too, written after the variants: `enum Shape { Dot, Box(i64, i64), fun area(self: *Self) -> i64 { ... } }`. They cannot define `drop` (`S0029`); their payloads are destroyed automatically. `self: Self` takes the receiver by value. Using a field or method that does not exist is reported as `S0030`.
- Compiler directives use `@[...]` (`@[inline]`, `@[noinline]`, `@[intrinsic("...")]`, `@[unsafe]`, `@[no_profile]`, `@[repr(C)]`), and FFI declarations use `extern "C" fun name(...) -> R;`.
- `@[unsafe]` marks a function whose author, not the compiler, guarantees that it is correct. Only such a function may call an `extern "C"` function, use the raw memory builtins (`ptr_offset`, `ptr_read`, `ptr_write`, `drop_in_place`, `slice_from_raw`, `str_from_raw`, `slice_ptr`, `str_ptr`), or cast a number to a pointer or a pointer to another pointee or to `*mut` (`S0038`). Any code may call it.
- `packed struct` specifies bit-packed layout with no padding.
- Structs and enums have finite size: a type that contains itself by value is rejected (`S0021`). Put the recursive part behind a pointer or a collection such as `Vec`.
- Go-style structural `interface`s constrain generic parameters (`fun sum![T: Numeric](xs: []T)`) and support explicit dynamic dispatch fat pointers where requested.
- **Bounds**: the body of a generic function or type is checked where it is written, whether or not anything uses it, so it can only do with a `T` what the bounds of `T` promise. The built-in bounds are `Numeric` (arithmetic), `Ord` (`<` and the other orderings; numbers, `char`, `str`), `Eq` (`==`; also `bool` and pointers), and `Hash` (fixed-width integers, `str`, `bool`); combine them with `+`. Any other bound names an interface. An argument that does not meet a bound is reported with each missing or different method (`S0008`).

---

## 4. Generics, Pointers & Expression Precedence

- **Bang-Bracket Generics (`![T]`)**: Uniform in declarations, type positions, and call sites (`struct Map![K, V]`, `const m: Map![str, i32] = ...;`, `parse![i64](s)`), eliminating `<>` vs comparison ambiguity.
- **Postfix Dereference & Address-Of**:
  - `p.*` dereferences a pointer `*T` / `*mut T`.
  - `v.&` and `v.&mut` take an immutable or mutable pointer to `v`.
  - Keeping `*`, `**`, and `&` strictly infix binary operators preserves single-pass Pratt parsing clarity.
- **Closures**: Explicit capture lists `fun[x, move y](a: i32) -> i32 { return a + x; }`.
- **Operators (Highest to Lowest Precedence)**:
  1. Postfix: `call()`, `@(opts)(args)`, `[idx]`, `.*`, `.&`, `.&mut`, `.field`, `?`
  2. Prefix unary: `-`, `+`, `~`, `not`, `cor`, `wait`, `move`
  3. Type cast: `x as T`
  4. Exponentiation: `**` (right-associative)
  5. Multiplicative: `*`, `/`, `%` (integer `/` and `%` truncate toward zero)
  6. Additive: `+`, `-`
  7. Bitwise shifts: `<<`, `>>`
  8. Bitwise `&`, then `^`, then `|`
  9. Comparisons: `==`, `!=`, `<`, `<=`, `>`, `>=`
  10. Logical `and`, then `or`
- **Conversions (`as`)**: Between fixed-width integers, `f32`, and `f64`, and between integers, `bool`, and `char`; narrowing drops the high bits, and a float out of range becomes the closest integer (NaN becomes `0`). Any fixed-width integer or float converts to `bigint` or `bigfloat`, integers and `bigint` also to `bigrat`, `bigint` to every integer and to `bigfloat`, and all three to `f32`/`f64`. Pointers convert to other pointers and integers. Anything else is an error (`S0034`).
- **Operand types**: Both sides of an operator have the same type; convert one with `as` (`a as i64 + b`). Arithmetic takes numbers; comparisons also take `str` (ordered byte by byte), `bool`, and pointers. Structs, enums, tuples, arrays, slices, unions, and `Any` have no built-in operators (`S0028`). `bigint` also has `&`, `|`, `^`, `~`, `<<`, and `>>`.
- **What stops the program**: fixed-width arithmetic wraps on overflow. Dividing by zero (`RT0001`), an index outside an array or slice (`RT0010`), and slice bounds that are outside it or out of order (`RT0011`) stop the program with a message. Shifting by the width or more, or by a negative amount, leaves `0`, or the sign when a signed number is shifted right.
- **Generic enum variants**: `Result.Ok(v)` takes its type arguments from the expected type (a `return`, an annotated binding, a parameter). Without one, write them out: `Result![i64, str].Ok(v)` (`S0022`). Variants are also reachable through a type alias: `type Res = Result![i64, str];` then `Res.Ok(v)`.

---

## 5. Unified Control Flow, Labels, `yield` & `with`-Style `Drop`

### Conditionals & `match`
- Headers require **no parentheses**: `if cond { ... } elif other { ... } else { ... }`.
- `match` arms are exhaustive: `bool` and enums need an arm for every value or variant, other types need a `_` arm. A missing value and an arm that can never be reached are errors (`S0033`).
- Patterns may be integers (also negative, of any width, and `bigint`), `char`, `str`, and `bool` literals. A pattern must fit the type of the matched value (`S0027`).
- Variant payload patterns are names or `_` (`Some(x)`, `Pair(_, b)`); literal or nested payload patterns such as `Some(3)` are rejected (`S0027`).
- Any `if`/`else`, `match`, `region`, or freestanding `{ ... }` block can produce a value via `yield`:

```text
const label = if x > 0 { yield "pos"; } else { yield "non-pos"; };
```

### Every Exit Has a Value
The language has no exceptions, so a declared type is a promise that every way out keeps:
- A function with a return type ends every path in a `return` of a value of that type. Reaching the closing `}` is an error (`S0032`), as is `return;` or a value of another type (`S0010`). A path that never ends (`for { ... }` without `break`) needs no `return`.
- A block, `if`, or `match` used as a value yields on every path (`S0032`), always the same type (`S0010`). An `if` used as a value therefore needs an `else`.
- `yield` outside such a block is an error (`S0011`).
- A function without a return type returns no value: `return;` is allowed and optional at the end, `return expression;` is an error, and so is using a call to it as a value (`S0010`).
- `main` takes no parameters and returns nothing, `i32`, `i64`, or `Result![(), E]`; anything else is an error (`S0036`). An `Err` is printed to `stderr` and ends the program with status 1.
- An error that a function can meet belongs in its type: `Result![T, E]` or `Option![T]`.
- `?` returns the failure from the current function, which must fail the same way: an `Option`, or a `Result` with the same error type (`S0018`). Convert a different error first: `read().map_err(...)?`.
- A `Result` cannot be left unused (`S0037`). Write `_ = f();` to discard it on purpose.

### Unified `for` Loops (`then` / `finally`)
All looping forms consolidate cleanly under `for` (no `while` or `in` keyword):
1. Infinite: `for { ... }`
2. Condition: `for cond { ... }`
3. Range / iterator / channel: `for item <- items { ... }` (and optional index `for idx, item <- items { ... }`). `for i <- a..b` counts from `a` up to, but not including, `b`, both of the same fixed-width integer type.
4. C-style 3-clause: `for var i = 0; i < n; i += 1 { ... }`

Optional post-loop clauses execute cleanly in deterministic order:
- `then { ... }`: runs **only** if the loop terminated normally without `break` or `return` (with access to loop-header state when exited cleanly).
- `finally { ... }`: **always** runs when control leaves the loop (normal completion, `break`, `return`, or coroutine unwind), **before** loop-scoped values drop and before enclosing function cleanup.

### Uniform `:label` Prefixes
Any control construct can be labeled via a leading `:label`:
- `:outer for row <- grid { ... break :outer; }`
- `:pick if a { ... yield :pick 1; } else { yield :pick 2; }`
- `:io { const f = File.open(path)?; ... yield :io f.read_all()?; }`
- `:m match tag { ... }` and `:arena region r { ... }`

### `Drop`-Driven `{}` Scopes (No `defer` Keyword)
There is **no `defer` keyword**. Any type implementing the compiler-recognized `Drop` interface (`fun drop(self: *mut Self)`) runs deterministically in reverse declaration order on **every exit** from its enclosing `{ ... }` block (fallthrough, `yield`, `break`, `continue`, `return`, `?`, or coroutine cancellation):

- **Python `with`-style scoping**: Freestanding `{ ... }` or `:lbl { ... }` blocks isolate resources tightly so file handles, locks, and `Region` arenas drop cleanly before continuing.
- **Prelude `drop`**: Early destruction uses the stdlib prelude inline function `fun drop![T: Drop](val: move T) {}`. Trivial value types (integers, raw `*T` pointers) fail at compile time if passed to `drop(...)`, while user-defined move-only resources run their destructor immediately without needing a keyword.
- **Ad-hoc cleanup**: Raw C FFI handles and one-off rollbacks use stdlib `ScopeGuard` (`const _guard = guard(fun[...]() { ... });`).
- **Destruction is structural**: a struct's own `drop` runs first, then its fields are destroyed in declaration order. Enums, tuples, arrays, and unions destroy the members they hold. A `drop` method must not forward to its fields, and calling `x.drop()` directly is rejected (`S0026`).
- **Temporaries**: a value that nothing takes over is destroyed when its statement ends (a condition's temporaries: once the condition is evaluated). `var p = make().&;` keeps the pointee alive until `p`'s block ends.

### Ownership & `move`
A value whose type needs destruction has exactly one owner. Ownership moves as follows:

| Use of an owning local `x` | Effect |
|---|---|
| `return x;`, `yield x;`, or `x` inside a variant, struct, tuple, or array literal that is returned or yielded | Moves `x` implicitly. |
| Any other by-value use: passing `x` to a function, assigning or storing it, sending it on a channel, `x?` | Needs `move x`, otherwise `S0023`. |
| `x.&`, field access, operators, formatting, `match x` | Borrows; `x` keeps ownership. |

- `bigint`, `bigrat`, and `bigfloat` behave as plain numbers, and `Chan![T]`, function values, and `Any` are shared handles: using them by value duplicates them instead of requiring `move`.
- A value reached through a field, element, pointer, or borrowed binding cannot be moved out (`S0024`): borrow it with `.&`, or replace the whole value. `ptr_read`/`ptr_write` are the unchecked escape hatch.
- Using a binding that may have been moved, on any path, is an error (`S0012`). Assigning a new value makes it usable again; the old value, if still owned, is destroyed first.
- `match` on a fresh value or on `move x` hands the payload to the arm: bound payloads belong to their bindings, unnamed ones are destroyed when the arm ends. `match x` on a variable only borrows: its bindings refer to `x`'s payload and cannot be moved out.
- Function parameters own their argument. Closures capture with `move x` (the environment owns `x`), copy numbers and shared handles, and refer to other owning values in place.
- Copies of a function value share one environment, destroyed with the last copy, so a closure may outlive the function that created it. One that refers to a variable in place holds a reference to it, and follows the rules below.
- Copies of an `Any` share its content in the same way. Values that can only be moved do not fit in it (`S0025`); use `Union![...]`.
- Moving an owned value out of a `region` block copies what it owns into the destination's memory (`yield`, `return`, `?`, and assignment to an outer variable). `str` never owns its bytes. `f"..."` gives a `String`, which takes its memory from the active region or else the heap and is destroyed with its owner. Formatting straight into `print`, `println`, or `buf.write_str` builds no string.
- A bare `cor f(...);` statement runs the task detached. A `Task![T]` that is kept and then dropped un-awaited is cancelled.

### References (`*T`, `*mut T`, `[]T`, `str`)

A reference does not own what it points to. The compiler checks each function on its own, and at a call looks only at the callee's signature:

- **A reference cannot outlive its target** (`S0041`). Returning a reference to a local or a temporary, storing one through a pointer the caller gave, or using one after its target's block or statement ended is an error. `const v: str = f"..."` refers to a `String` that ends with the statement; keep the `String` in a variable and lend it instead. Array temporaries without a destructor last until the function returns.
- **While a reference is still used, its target cannot change** (`S0042`). Assigning, moving, or lending a variable as `*mut` ends every other reference to it; using it in any way ends a `*mut` reference to it. A value has any number of `*T`, or one `*mut T`, at a time. So a `Vec` cannot change while a pointer from `get` is still used, and one call cannot get both `x.&mut` and `x.&` (it may read `x` while computing its other arguments: `v.push(v.len())`). Handing on a `*mut` you hold ends what was derived from it.
- **Signatures**: a returned reference may point into any argument, the method's object included. A `*mut` argument that can hold references of some type may keep any argument's reference of that type.
- **Closures** that refer to variables in place hold references to them.
- **Coroutines** (`S0043`): a task keeps its arguments' references until it is waited for. Changing what one of them points to before that, or lending it `*mut` to a second task, is an error. Several tasks may share a `*T`. A detached coroutine and a value sent on a channel hold no references other than to constants; share through `Arc![Mutex![T]]` or send owned values.
- **Graphs**: inside a `region r` block, `r.alloc(value)` moves a value into the region and returns a `*T` valid until the region ends, so nodes may point at each other, cycles included. The values are destroyed when the region ends or is reset, newest first. A value whose `drop` could see references (a struct with its own `drop` and reference fields) cannot be given to a region (`S0044`). Links that change after creation go in a `Cell`; lists of neighbours in a `RefCell`, whose `borrow()`/`borrow_mut()` guards stop the program when they conflict (`RT0013`).
- Values that several owners change belong in a `core.Cell![T]`, which is changed through a `*Cell`. Cells and `Rc` belong to one coroutine: passing one, or a pointer to one, to `cor` or a channel is an error (`S0043`). `Mutex.lock` and the atomics take `*Self`, so tasks share them as `*T`. Containers keep their memory in `RawPtr` fields, which are not references: `Vec![i64]` holds none, `Vec![str]` does.

---

## 6. Modules & Project Manifest (`slang.toml`)

`simple_lang` uses Go-style **Directory = Module** compilation without header files:

- A `slang.toml` manifest at the workspace root defines package name, toolchain edition, module search paths, and dependencies.
- Every `.sl` file in a directory shares the same module namespace; symbols are indexed across a **two-pass frontend** so functions, structs, and constants may reference each other regardless of declaration order inside the module.
- Imports form an **acyclic module DAG**; circular module imports are rejected cleanly.
- Each compiled module emits a relocatable object file (`module.o`) alongside a compact binary interface artifact (`.slmod`) storing exported signatures, generic AST/HIR templates, `allocates` flags, and dual-entry coroutine metadata for fast partial and incremental builds.

---

## 7. Dynamic Sums (`Any`, `Union`), Pattern Matching, `select` & Compiler Directives

- **`Any`**: A dynamically typed value represented as `{ *SlangTypeDesc, *void }` carrying a static runtime type descriptor and the value: plain data up to 8 bytes inline, anything else in a reference-counted box. Any concrete type implicitly converts to `Any`.
- **`Union![T1, T2, ...]`**: A tagged union over a fixed set of distinct types (`{ i32 tag, [max_size x i8] payload }`). Any member type `Ti` implicitly converts to `Union![T1, ...]`.
- **Type Patterns & `if const`**: `match` arms and `if const` / `if var` branches accept `x: Type` (narrowing `Any` or `Union![...]`), `x: Enum.Variant` (shorthand for single-payload variant destructuring), and `Enum.Variant(x)`.
- **Go-style `select`**: `select { v <- ch1 { ... } ch2 <- val { ... } _ { ... } }` polls non-blocking channel receive (`v <- ch` or `v, ok <- ch`) and send (`ch <- val`) arms, executing the first ready arm or `_` default, or yielding cleanly until an arm is ready.
- **Compiler Directives (`@[...]`)**: Attributes such as `@[inline]`, `@[noinline]`, `@[unsafe]`, `@[no_profile]`, `@[repr(C)]`, and `@[intrinsic("...")]` (lowering atomic loads/stores/RMW/CAS, fences, and region intrinsics directly to LLVM IR).
