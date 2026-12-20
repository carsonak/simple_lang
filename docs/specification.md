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
  - Line comments begin with `//` and terminate at `\n`, `\r\n`, or `EOF`. Lines beginning with `///` (not `////`) are preserved as `DocCommentLine` tokens. <!-- rule: lex.comment_line accept-only -->
  - Block comments use `/* ... */` and **nest arbitrarily** (`/* outer /* inner */ */`). Comments beginning with `/**` (not `/***/`) are preserved as `DocCommentBlock` tokens while retaining full nesting. Unclosed block comments report a structured `L0001` diagnostic anchored to the opening `/*`. <!-- rule: lex.comment -->
- **Identifiers & Keywords**:
  - Identifiers match `[A-Za-z_][A-Za-z0-9_]*`. <!-- rule: lex.identifier accept-only -->
  - Letters beyond ASCII are allowed too, as Unicode Standard Annex #31 defines them for Unicode 17.0.0: a name starts with an `XID_Start` character or `_`, and goes on with `XID_Continue` characters, so `größe`, `Δt` and `计数器` are names. A name must be in normal form C (`L0011`): a letter and a separate accent that NFC joins into one character are written as that one character. `$` and `.` never belong to a name, so a name never clashes with one the compiler makes. `std` writes its names in ASCII. <!-- rule: lex.unicode_name -->
  - Reserved keywords (35): `and`, `as`, `break`, `const`, `continue`, `cor`, `else`, `enum`, `false`, `finally`, `fits`, `for`, `fun`, `if`, `import`, `interface`, `match`, `move`, `mut`, `not`, `op`, `or`, `packed`, `pub`, `region`, `return`, `self`, `Self`, `struct`, `then`, `true`, `type`, `var`, `wait`, `yield`.
  - Note: `let`, `in`, `exit`, `while`, and `fn` are ordinary identifiers (not keywords).
- **Untyped Integer Literals & Radices `2..62`**:
  - Unprefixed numbers default to **base 10**.
  - Supported literal prefixes (case-insensitive prefix letters): <!-- rule: lex.number -->
    - `0b` / `0B`: binary (base 2, digits `0..1`)
    - `0o` / `0O`: octal (base 8, digits `0..7`)
    - `0x` / `0X`: hexadecimal (base 16, digits `0..9`, `A..F`, `a..f`)
    - `0z` / `0Z`: base 62 (digits `[0-9A-Za-z]`, where `0..9` = `0..9`, `A..Z` = `10..35`, `a..z` = `36..61`)
  - Explicit multi-base `BigInt::parse_radix(text, radix)` supports `2..62`:
    - Bases `11..36` strictly use `[0-9A-Z]` (uppercase alphabet only).
    - Bases `37..62` extend the digit set with lowercase `[a-z]` for `36..61`.
  - Single `_` separators are valid between digits (`1_000_000`, `0xFF_00`); leading, trailing, or consecutive `__` separators are rejected. <!-- rule: lex.separator -->
  - All integer literals are **untyped arbitrary-precision integers** (no `n` suffix, avoiding any conflict with base-62 digits): they coerce to contextual types (`i1..i512`, `u1..u512`, `isize`, `usize`, `bigint`, `f32`/`f64`) with compile-time bounds checking, default to `i64` when unannotated, and automatically promote to `bigint` if their value exceeds `i64` range. <!-- rule: type.literal -->
- **Floating-Point Literals**:
  - Decimal floats support fractional parts and/or scientific exponents with `_` digit separators: `3.14`, `1_000.5e-3`, `1e10`, `2_5E+3`. <!-- rule: lex.float accept-only -->
  - A `.` after digits only begins a fractional part when immediately followed by a digit, so method calls such as `123.abs()` remain unambiguous. <!-- rule: lex.method_on_number accept-only -->
- **Characters, Strings, Raw Strings & Format Strings**:
  - Single-quoted `char` literals (`'a'`, `'\n'`, `'\x7F'`, `'\u{1F600}'`) represent a single validated Unicode scalar value (`0..0x10FFFF`, excluding UTF-16 surrogates). <!-- rule: lex.char -->
  - Double-quoted strings `"..."` support escape sequences for double-quote, single-quote, backslash (`\\`), newline (`\n`), tab (`\t`), carriage return (`\r`), NUL (`\0`), hex byte (`\xNN`), and Unicode scalar (`\u{H...}`, 1–6 hex digits encoded as UTF-8). <!-- rule: lex.escape -->
  - A `str` is always UTF-8, so a literal whose escapes spell other bytes is an error (`S0040`). Byte strings `b"..."` have the same escapes, hold any bytes, and are `[]u8`. <!-- rule: lex.utf8 -->
  - Raw strings `r"..."` and hash-delimited `r#"..."#` (any matching count of `#`) disable escape processing. <!-- rule: lex.raw -->
  - Format strings `f"..."` support arbitrary interpolated expressions inside `{...}`, literal braces via `{{` and `}}`, nested strings/format strings, and optional `:spec` format specifiers (e.g., `f"val={x + 1:x}, b62={n:z}, pi={p:.2f}"`). <!-- rule: lex.format -->
  - Every value can stand in a format string. A struct, enum, tuple, array, or slice shows its parts as they are written in a program, unless its type has a `fmt` method; an `Any` or `Union![...]` shows what it holds; a function, task, or channel shows its type. `{x:r}` shows any value as it is written in a program. <!-- rule: format.value accept-only -->
  - A specifier is `[[fill]align][sign][#][0][width][.precision][letter]`. All parts are optional, and it must fit the type (`S0058`): <!-- rule: format.fit -->
    - `align` is `<`, `>`, or `^`, and `fill` is the character before it (a space when left out). Every value takes a `width`, up to 65535, counted in characters. Numbers go to the right of it, other values to the left.
    - `sign` is `+` or a space, which stands before numbers from zero up. `0` puts zeros between the sign and the number. `#` adds `0x`, `0X`, `0b`, `0o`, or `0z`. A negative number in another base has a minus sign: `{-255:x}` is `-ff`.
    - `precision` is the number of digits after the point, for `f32`, `f64`, and `bigfloat`. Without a letter it means `f`.
    - The letters are `d`, `x`, `X`, `b`, `o`, and `z` (base 62) for integers, `f`, `e`, and `E` for numbers with a fraction, `s` for text, and `r` for every value. Without a specifier, `f32` and `f64` show six significant digits.
  - Text for stdout is collected. It is written when there is much of it, when the program ends or stops with an error, before something goes to stderr, and before stdin is read; on a terminal, at the end of each call. The text of one call stays together, whichever coroutines print. When it cannot be written, the program stops (`RT0018`). <!-- rule: output.buffer -->
  - `fun fmt(self: *Self, buf: *mut FmtBuf)` and `fun repr(self: *Self, buf: *mut FmtBuf)`, which write a value, and the destructor `fun drop(self: *mut Self)` are called by the language, so they have exactly these parameters and no result (`S0055`). Their names mean nothing else on a type. <!-- rule: method.fixed -->
- **Operators & Punctuation**:
  - `<-` is lexed as a single `LeftArrow` token (used for `for item <- items` range loops and channel operations `ch <- val`; write `a < -b` with a space for comparison against a negated operand). <!-- rule: lex.arrow accept-only -->
  - `**` / `**=` denote exponentiation; `^` / `^=` denote bitwise XOR.
- **Errors**: a token that cannot start or continue what stands before it is an error.
  - A character that starts no token (`L0006`). <!-- rule: lex.token -->
  - `!` on its own: write `not`, or `!=` (`L0005`). <!-- rule: lex.not -->
  - A string without a closing quote (`L0004`). <!-- rule: lex.string -->
  - Something other than a declaration outside of functions (`P0002`). <!-- rule: syntax.declaration -->
  - Something other than a field or method in a struct (`P0003`). <!-- rule: syntax.struct -->
  - `self` outside of a method, or after another parameter (`P0013`), or with a type other than `Self`, `*Self`, or `*mut Self` (`P0001`). <!-- rule: syntax.receiver -->
  - Variants that no comma separates (`P0001`). The comma after the last one is optional. <!-- rule: syntax.enum -->
  - Statements that no `;` ends (`P0001`). <!-- rule: syntax.semicolon -->
  - Something else where a type (`P0004`) <!-- rule: syntax.type -->, a pattern (`P0007`) <!-- rule: syntax.pattern -->, or an expression (`P0009`) <!-- rule: syntax.expression --> belongs.
  - A label before anything but a block, `if`, `match`, `for`, or `region` (`P0005`, `P0008`). <!-- rule: syntax.label -->
  - An option of `region` other than `cap` and `from`, or options without a name for the region (`P0006`). <!-- rule: syntax.region -->
  - A format specifier that is none (`P0012`). <!-- rule: format.spec -->
  - One mistake gives one error, and the rest of the file is still checked. <!-- rule: syntax.recovery -->

---

## 3. Bindings, Types & Structs

### Bindings & Safe Zero-Initialization
- `const x = 10;` declares an **immutable** binding (with optional explicit type `const x: i32 = 10;`). When initialized by a compile-time constant expression it is compile-time folded (and usable in type positions such as `[MAX_SIZE]u8`); module-level `const` declarations require compile-time constant initializers. A module-level `const` may also be an array of numbers, `bool`, `char`, or `str`, written as a list or as `[value; length]` (`const SBOX: [256]u8 = [...];`). It is stored once in read-only memory: indexing and slicing it copy nothing, and `var t = SBOX;` makes a copy that can change. <!-- rule: const.value -->
- `var count = 0;` declares a **mutable** binding (never-reassigned `var`s optimize identically to `const` under SSA).
- **Immutable means all of it**: fields and elements of a `const`, a parameter, or a pattern binding cannot be assigned or borrowed with `.&mut`, and nothing can be changed through a `*T` or a `[]T` (`S0005`). Take a `var`, a `*mut T`, or a `[]mut T`. <!-- rule: type.immutable -->
- **Types never convert silently**: an initializer, assignment, argument, field, or sent value must have the declared type (`S0010`). The exceptions lose nothing: number literals take the type they are used as, a list that is written where a slice is needed is a slice (`sum([1, 2])`), and any member serves as its `Union![...]` or `Any`. <!-- rule: type.mismatch -->
- **Lending as another type** is written with `as`. It copies nothing, and the result is a reference to the same value: <!-- rule: type.lend -->

  | From | To | Also |
  | --- | --- | --- |
  | `String` | `s as str` | `s[..]` |
  | `str`, `String` | `s as []u8` | |
  | Array, `Vec`, and other types with `op [..]` | `a as []T`, or `a as []mut T` if `a` can be changed | `a[..]` |
  | `[]mut T` | `xs as []T` | `xs[..]` |
  | `*mut T` | `p as *T` | |

  `a[..]` gives a `[]mut T` where one is needed and `a` can be changed. The object of a method call is lent by itself: `v.push(x)` and `v.len()` need neither `.&mut` nor `as`. `panic`, `assert`, and `check` print their message, so they take a `str` or a `String`.
- **Constants have types** by the rules of any other expression: with `const A: u8 = 5;`, `A + 1` is a `u8`, and a `u16` needs `A as u16`. The compiler computes `as`, the operators of integers and `bool`, and `+ - * /` and comparisons of floats. What would stop the program or divide a float by zero is no constant (`S0003`). <!-- rule: const.type -->
- **Constants in order**: constants and type aliases may refer to ones declared later, but not to themselves, also not through others (`S0002`). <!-- rule: const.cycle -->
- **Names are known**: a name that nothing in reach declares (`S0006`) and a field or method that the type does not have (`S0030`) are errors. <!-- rule: name.known -->
- `_ = expr;` evaluates `expr` and destroys the result at once. <!-- rule: bind.discard accept-only -->
- **Zero values**: `var x: T;` and `T()` mean the same. If `T` has a constructor `new`, it runs, with its default arguments. Otherwise the value is all zero: `0`, `false`, an empty `str`, slice, or `String`, and for arrays, tuples, and structs the zero value of each part, made by the part's own constructor if it has one. An enum starts as its first variant if that holds no value, so an `Option` starts as `None`. Pointers, functions, tasks, other enums, types whose `new` needs arguments, and types with such a part have no zero value (`S0020`). <!-- rule: type.zero -->
- **Names that are not values**: the name of a type, a module, or a function that the compiler provides, such as `println`, cannot be stored or passed on (`S0047`). <!-- rule: name.value -->
- **Arrays**: `[a, b, c]` lists the elements and `[value; length]` repeats one value that can be copied, with a length known at compile time (`[0 as u8; 4096]`). <!-- rule: type.array_length --> Elements have one type. Number literals take the type of the first element that is no literal: with `x: u8`, `[1, x]` is a `[2]u8`. <!-- rule: type.array_elements -->
- **One name once**: two fields, variants, parameters, or bindings of the same scope cannot share a name (`S0001`). A binding in an inner block may shadow one outside it. <!-- rule: name.once -->
- **Tuple Destructuring**: `const (q, r) = divmod(17, 5);` unpacks tuple values directly into bindings. <!-- rule: bind.tuple -->

### Primitive & Arbitrary Bit-Width Types
- **Signed/Unsigned Integers**: Zig-style `i1..i512` and `u1..u512` lowering directly to LLVM `iN` types (for example, `i24`, `u12`, `i64`, `u256`, `u512`), plus pointer-sized `isize` and `usize`. Every fixed-width integer and float type supports `T()` (zero value), `T.min()`, and `T.max()`. <!-- rule: type.wide accept-only -->
- **Arbitrary-Precision Numbers**: `bigint` (exact arbitrary-precision integer with truncated-toward-zero `/` and `%` matching fixed-width `sdiv`/`srem`), `bigrat` (exact reduced rational $p/q$), and `bigfloat` (configurable-precision floating-point with `sqrt`, `exp`, `ln`, `log2`, `log10`, `log`). `r.num()` and `r.den()` give a `bigrat`'s numerator and positive denominator in lowest terms, and `n.bit_len()` the bits a `bigint`'s magnitude needs, as a `usize` (0 for zero). `bigrat.from_i64(p, q)`, `bigfloat.from_i64(n, digits)` and `bigfloat.from_bigint(n, digits)` make the other kinds; `digits` is the precision in decimal digits. <!-- rule: big.parts -->
- **Floats, Chars & Text**: `f32`, `f64`, `bool`, Unicode scalar `char` (`i32`), UTF-8 `str` slice. A `str` only looks at text; `String` owns it.
- **`String`**: built in, growable, always UTF-8. `String()` is empty and `String(s)` copies a `str`, so `String(s as str)` copies another `String`. It has `push_str`, `push_char`, `clear`, `as_str`, `len`, and `as_bytes`, and is lent as a `str` with `s as str`. Comparisons and `match` look at its text. It moves like other owned values, and is destroyed with its block. <!-- rule: type.string accept-only -->
- **Text is bytes that are always UTF-8**: `s.len()`, `s[i]`, and `s[from..to]` count bytes, and `s[i]` is a `u8` that can only be read. `for c <- s` goes through the characters, each a `char`, and in `for i, c <- s`, `s[i..]` starts with `c`. `str.from_utf8(bytes)` gives a `Result![str, Utf8Error]`: the same bytes as a text, or in `at` the position of the first wrong one. <!-- rule: type.text -->
- **Compound Prefix Types**:
  - Immutable pointer: `*T`, mutable pointer: `*mut T`
  - Slice: `[]T` (elements can only be read) and `[]mut T`, fixed-size array: `[N]T`. A slice of an array, `a[1..3]`, is `[]mut T` if the array can be changed. <!-- rule: type.slice -->
  - Tuple: `(A, B)` (and unit `()`), positional `.0`/`.1`, also one after the other as in `t.0.1` <!-- rule: type.tuple -->
  - Function type: `fun(A, B) -> R`
- **Size and alignment**: `size_of![T]()` gives the bytes that a `T` takes in an array, `align_of![T]()` the number its address is a multiple of, both as `i64` and known while compiling. A struct may be stored with its fields in another order than written, so that it has fewer unused bytes; `slangc build --emit=layout` shows the order and the unused bytes. A type without values, such as `()`, takes 0 bytes and has alignment 1. <!-- rule: type.size -->

### Structs & Interfaces (No Class Hierarchy)
- Structs store data fields and explicit-`self` methods; **there is no inheritance, `virtual` class tree, `|>`, or UFCS**:

```slang
struct Vec2 {
    x: f64;
    y: f64;

    fun norm_sq(self: *Self) -> f64 {
        return self.x * self.x + self.y * self.y;
    }
}
```
- Struct construction uses `Type.{ field: val }`, context-inferred `.{ field: val }`, or constructor calls `Type(args...)` / `Type![T](args...)` invoking `fun new(...) -> Self` (with optional default parameter values). <!-- rule: struct.literal -->
- Enums take methods too, written after the variants: `enum Shape { Dot, Box(i64, i64), fun area(self: *Self) -> i64 { ... } }`. They cannot define `drop` (`S0029`); their payloads are destroyed automatically. `self: Self` takes the receiver by value. <!-- rule: enum.drop -->
- Compiler directives use `@[...]` (`@[inline]`, `@[noinline]`, `@[intrinsic("...")]`, `@[unsafe]`, `@[no_profile]`, `@[test]`, `@[traps("RT0010")]`), and FFI declarations use `extern "C" fun name(...) -> R;`. A function mark that does not exist is an error (`S0052`). <!-- rule: fun.directive -->
- `@[layout(c)]` (above) and `@[derive(Ord)]` are marks of a struct too. Three marks on a struct are for authors of `@[unsafe]` methods. `@[cell]` says that a `*T` is enough to change a `T`. `@[coroutines(any)]` says that several coroutines may use a struct although it has a `RawPtr` field, which otherwise keeps it in one; `@[coroutines(one)]` keeps a struct without such a field in one. A mark that is unknown or changes nothing is an error (`S0052`). <!-- rule: share.mark -->
- `@[unsafe]` marks a function whose author, not the compiler, guarantees that it is correct. Only such a function may call an `extern "C"` function, use the raw memory builtins (`ptr_offset`, `ptr_read`, `ptr_write`, `drop_in_place`, `relocate_in_place`, `forget`, `slice_from_raw`, `str_from_raw`, `slice_ptr`, `str_ptr`), use a `RawPtr`, or cast a number to a pointer or a pointer to another pointee (`S0038`). Any code may call it. No code, `@[unsafe]` or not, may cast a `*T` to a `*mut T` (`S0066`): to change what lies behind a `*T`, put a cell there. What an `@[unsafe]` function vouches for includes the promises pointers make: nothing changes what a `*T` leads to while it is lent, unless a cell lies there, and nothing else reaches what a `*mut T` leads to; the optimiser relies on both, so writing through a `*mut T` made from a `RawPtr` or an address of something lent as `*T` is undefined. <!-- rule: unsafe.raw -->
- `@[unsafe(call)]` marks a function whose callers, not its author, must make sure that it is used correctly, such as one whose memory another process may change. Only `@[unsafe]` functions may call it or take it as a value (`S0038`), as for an `extern "C"` function. It counts as `@[unsafe]` itself. `@[unsafe]` takes no other argument (`S0052`). <!-- rule: unsafe.call -->
- **`RawPtr`** is an address without an element type, like `void*` in C. The raw memory builtins take and return it, and so does memory from C functions. `p as RawPtr` makes one from any pointer, and `r as *T` or `r as *mut T` makes a pointer from it. It is not a reference: the compiler does not check how long what it points to lives. Ordinary code can hold, move and destroy a struct with a `RawPtr` field, but not use the field (`S0038`). `*u8` is a reference like every other pointer. <!-- rule: unsafe.rawptr -->
- **`packed struct`**: each field takes exactly its bits, the first one the lowest, and the total is rounded up to whole bytes: `packed struct { on: bool; mode: u3; level: u4; }` takes one byte. Fields are integers, `bool`, `f32`, `f64` and other packed structs (`S0053`). They are read and assigned like others, but have no address, so `h.mode.&` and methods that take `self: *Self` do not work on them (`S0054`). `h as u8` and `x as H` convert to and from an integer with as many bits. Two coroutines cannot change different fields at the same time, since they share bytes. In other structs, every field takes whole bytes. <!-- rule: struct.packed -->
- **Field order**: the compiler stores the fields of a struct with the largest alignment first, keeping the written order among fields of the same alignment. A program sees no difference: literals are evaluated, fields printed, compared, written as JSON and destroyed in the written order. Two structs with the same fields are still different types. <!-- rule: type.field_order accept-only -->
- **`@[layout(c)]`** keeps the written order, as C does. A struct in the signature of an `extern` function, by value, behind a pointer or in an array, must have it (`S0065`), since the other language reads its fields where it declared them. A `packed struct` keeps its order without it. <!-- rule: type.layout_c -->
- Structs and enums have finite size: a type that contains itself by value is rejected (`S0021`). Put the recursive part behind a pointer or a collection such as `Vec`. <!-- rule: type.size -->
- **Interfaces** list methods, and a type that has them fits without saying so. As a bound, `fun total![T: Shape](s: *T)`, the compiler makes a function for each type (`S0008` for a type that does not fit). <!-- rule: generic.interface -->
- **`fits` blocks**: `fits Shape for Square { fun area(self: *Self) -> i64 { ... } ... }` says that a type fits and holds the methods that make it fit. It holds each method of the interface with its signature, and no other (`S0008` at the block). The methods are methods of the type, written in the type's module, and visible wherever the type is. Bounds on the type's parameters, `fits Display for Pair![A: Display, B: Display]`, make the fit hold for the instances that meet them; the others are still valid types. Built-in bounds such as `Ord` are not fitted with a block. <!-- rule: iface.fits_block -->
- **Testing a fit**: `T fits Shape` is a `bool` that says whether the type `T` fits, decided while compiling. In the first branch of `if T fits Shape { ... }`, a `T` has the methods of `Shape`, and in each instance of a generic function only the branch that applies is made. `x fits Shape` on a value means exactly `match x { _: *Shape => true, _ => false }`. <!-- rule: iface.fits_test -->
- **Interfaces as values**: a `*Shape`, a `*mut Shape`, or an `Owned![Shape]` leads to a value of any type that fits, and a call finds the method while the program runs. They are made with `as` and nothing else, from a pointer to a struct or an enum, or from an `Owned` of one: `circle.& as *Shape`, `Owned(circle) as Owned![Shape]` (`S0034` for other values, `S0008` for a type that does not fit). A `*mut Shape` serves as a `*Shape`. There is no way back to the type; `Any` is for that. `Shape` alone is not the type of a value (`S0062`). Two pointers are equal when they lead to the same value. <!-- rule: interface.value -->
- **Which interfaces can be values**: those where each method takes `self: *Self` or `self: *mut Self`, has no type parameters, and names `Self` nowhere else (`S0063`). Others are only bounds. <!-- rule: interface.methods -->
- **References and interfaces**: a `*Shape` is a reference as any other. An `Owned![Shape]` holds none, since its type would not show them, so its value must not be of a type that may (`S0041`). A method that is called through an interface keeps none of its arguments: a type whose method could do so, because `self` has a place for such a reference, does not become a `*mut Shape` (`S0041`). <!-- rule: interface.lend -->
- **Interfaces and coroutines**: a value behind an interface stays in one coroutine, unless the interface is marked `@[coroutines(any)]`. Then each type that becomes one must be allowed to go to another (`S0043`). <!-- rule: interface.coroutines -->
- **Bounds**: the body of a generic function or type is checked where it is written, whether or not anything uses it, so it can only do with a `T` what the bounds of `T` promise. The built-in bounds are `Numeric` (arithmetic), `Ord` (`<=>`, `<` and the other orderings), `Eq` (`==`), `Hash` (being the key of a hash map), `Copy` (values without a destructor and without a `*mut` inside), and `Word` (what a processor changes in one step: integers of 8, 16, 32, or 64 bits, `bool`, and `char`; they are also `Copy` and `Eq`); combine them with `+`. Any other bound names an interface. An argument that does not meet a bound is reported with each missing or different method (`S0008`). <!-- rule: generic.bounds -->
- **Lengths as parameters**: `fun sum![N: usize](a: [N]i64)` takes an array of any length. `N` follows from the argument, or is written as a number or the name of a constant: `zeros![3]()`, `zeros![SIZE]()`. In the body it is a `usize` constant, and the length of an array is `N` alone, not a computation with it (`S0007`). Structs and enums can have such parameters too. A length where a type is expected is an error, as is the reverse (`S0008`). <!-- rule: generic.length -->
- **Type arguments of the owner**: `Type.make(args)` finds the arguments of `Type` as a function call does, from what is passed: `Vec.from([1, 2])` is `Vec![i64].from([1, 2])`. What the arguments do not tell has to be written (`S0022`). <!-- rule: generic.owner -->

---

## 4. Generics, Pointers & Expression Precedence

- **Bang-Bracket Generics (`![T]`)**: Uniform in declarations, type positions, and call sites (`struct Map![K, V]`, `const m: Map![str, i32] = ...;`, `parse![i64](s)`), eliminating `<>` vs comparison ambiguity. <!-- rule: generic.arity -->
- **Postfix Dereference & Address-Of**:
  - `p.*` dereferences a pointer `*T` / `*mut T`. <!-- rule: ref.operators -->
  - `v.&` and `v.&mut` take an immutable or mutable pointer to `v`.
  - Keeping `*`, `**`, and `&` strictly infix binary operators preserves single-pass Pratt parsing clarity.
- **Closures**: `fun[captures](a: i32) -> i32 { return a + x; }` is a function value. Its body sees its parameters, what it captures, and the names of the module. <!-- rule: fun.closure accept-only -->
- **Captures** are written out, and each says how it gets there. `x` copies the value, `move x` moves it, `x.&` and `x.&mut` take a reference, so that the name is a pointer inside: `fun[n.&mut]() { n.* += 1; }`. Nothing else can stand in the list (`P0015`): give it a name first. A value that cannot be copied needs `move` (`S0023`). Captured names are `const` in the body (`S0005`), since all copies of a closure share them, and cannot be moved out of it (`S0024`); a value that changes is captured with `x.&mut`, or lives in a `Cell`. <!-- rule: fun.capture -->
- **Operators (Highest to Lowest Precedence)**: <!-- rule: expr.precedence accept-only -->
  1. Postfix: `call()`, `@(opts)(args)`, `[idx]`, `.*`, `.&`, `.&mut`, `.field`, `?`
  2. Prefix unary: `-`, `+`, `~`, `not`, `cor`, `wait`, `move`
  3. Type cast: `x as T`
  4. Exponentiation: `**` (right-associative)
  5. Multiplicative: `*`, `/`, `%` (integer `/` and `%` truncate toward zero)
  6. Additive: `+`, `-`
  7. Bitwise shifts: `<<`, `>>`
  8. Bitwise `&`, then `^`, then `|`
  9. Comparisons: `==`, `!=`, `<`, `<=`, `>`, `>=`, `<=>`, and `fits`
  10. Logical `and`, then `or`
- **Conversions (`as`)**: Between fixed-width integers, `f32`, and `f64`, and between integers, `bool`, and `char`; narrowing drops the high bits, and a float out of range becomes the closest integer (NaN becomes `0`). Any fixed-width integer or float converts to `bigint` or `bigfloat`, integers and `bigint` also to `bigrat`, `bigint` to every integer and to `bigfloat`, and all three to `f32`/`f64`. Pointers convert to other pointers and integers. Anything else is an error (`S0034`). <!-- rule: expr.convert -->
- **Operand types**: Both sides of an operator have the same type; convert one with `as` (`a as i64 + b`). Arithmetic takes numbers; comparisons also take `str` (ordered byte by byte), `bool` (`false` is less), and pointers, whose addresses are compared. What a struct or an enum can do, its type says. Functions, unions, and `Any` have no operators. Anything else is an error (`S0028`). `bigint` also has `&`, `|`, `^`, `~`, `<<`, and `>>`. <!-- rule: expr.operands -->
- **Comparing values with parts**:
  - `a == b` compares two structs field by field, enums by variant and then by payload, and tuples, arrays, and slices element by element. `!=` is the opposite.
  - `a <=> b` is `Ordering.Less`, `Ordering.Equal`, or `Ordering.Greater`; `<`, `<=`, `>`, and `>=` follow from it. Tuples, arrays, and slices are ordered by the first part that differs, and a slice that another one starts with is less. A struct or an enum has an order only if its type says so: with `op <=>`, or with the mark `@[derive(Ord)]`, which takes the fields, or the variants and then their payload, in the order of their declaration. Every part needs an order then (`S0052`).
  - A type's own `op ==` or `op <=>` counts also where its values are parts of others.
  - Floats have `==`, but no `<=>`, since NaN has no place in an order. A struct with a `RawPtr` field or the mark `@[cell]` has no `==` of itself: an address does not say what is behind it. <!-- rule: op.compare -->
- **Hashing**: a type can be the key of a hash map (`Hash`) when all its parts can. Integers of a fixed width, `bool`, `char`, and `str` can; floats, big numbers, and pointers cannot. `op hash(self: *Self, h: *mut Hasher)` gives the hasher the parts that make two values equal. A type with an `op ==` of its own needs it, since equal values must have equal hashes. <!-- rule: op.hash -->
  - `op borrow(self: *Self) -> str`, or `-> []T`, says what stands for a value where it is only looked at: for `==`, `<=>`, and the hash, on either side of the operator. So a `String` equals a `str`, and a `Vec` a slice, with the same text or elements. Such a type has no `op ==`, `op <=>`, or `op hash` itself (`S0061`).
  - `core.Lent![K]` is how a key is given to a lookup: a `K` when that can be copied, else what `op borrow` returns, else a `*K`.
- **Operators of a type**: `op +(self: *Self, other: *Self) -> Self` in a struct or an enum says what `a + b` is. It lends both sides, which have the same type. Outside of the body, `op Type![T: Numeric].+(...)` can ask for bounds, like any method. <!-- rule: op.method -->
  - `== <=> + - * / % & | ^ << >>` take `self` and `other`; `-` and `~` can take `self` alone. `==` returns `bool`, `<=>` returns `Ordering`, and the others return `Self`.
  - `op +=(self: *mut Self, other: *Self)` and its like change `self` in place. Without it, `a += b` is `a = a + b`; what `a` refers to is found once. A different signature is an error (`S0060`).
  - `op hash`, `op borrow`, `op deref`, `op deref_mut`, `op iter`, and `op iter_move` have names instead of symbols.
  - All other symbols cannot be defined (`P0018`): `!=`, `<`, `<=`, `>`, and `>=` follow from `==` and `<=>`, `and`, `or`, `=`, and `**` mean the same for every type, and `x[k] = v` writes to the place that `op []mut` returns. An operator has no `pub`: whoever can use the type can use it. <!-- rule: op.symbol -->
- **Order**: operands, arguments, elements, and indexes are evaluated from left to right, as they are written: named arguments and the fields of a struct literal too, whatever their order in the declaration. Defaults come after the arguments of the call. An assignment makes its value first and then finds the place that receives it, also for `+=` and the like. <!-- rule: expr.order -->
- **What stops the program**: some mistakes show only while a program runs. It then ends with a code and a message:
  - Integer `/` and `%` by zero, also of `bigint`, `bigrat`, and `bigfloat` (`RT0001`). A float gives infinity or NaN. <!-- rule: trap.division -->
  - An index outside an array, slice, `Vec`, or `Deque` (`RT0010`). <!-- rule: trap.index -->
  - Slice bounds that are outside the array or slice, or out of order (`RT0011`). <!-- rule: trap.slice -->
  - `map[key]` with a key that is not in the `HashMap`, also where a value is assigned to it (`RT0019`). <!-- rule: trap.key -->
  - A negative exponent of an integer, or one that gives a `bigint` of more than 2^30 bits (`RT0005`). <!-- rule: trap.power -->
  - Shifting a `bigint` by a negative amount, or left by more than 2^30 (`RT0005`). Shifting a fixed-width integer by its width or more, or by a negative amount, leaves `0`, or the sign when a signed number is shifted right. <!-- rule: trap.shift -->
  - Converting NaN or infinity to `bigint`, and the square root of a negative `bigfloat` (`RT0006`). <!-- rule: trap.number -->
  - No memory left, or a size that no memory can have, such as `Vec![i64](cap: 1 << 61)` (`RT0003`). <!-- rule: trap.memory -->
  - Calls that are nested too deeply, or local arrays that are too large, for the stack (`RT0017`). <!-- rule: trap.stack -->
  - Taking the result of a task a second time when it can only be moved (`RT0008`). <!-- rule: trap.task -->
  - Using a container whose region has ended (`RT0002`). <!-- rule: trap.region -->
  - Text from bytes that are not UTF-8, where a function does not return a `Result` (`RT0012`). <!-- rule: trap.utf8 -->
  - `text[from..to]` that cuts a character of several bytes (`RT0020`). The message says where it starts and ends. <!-- rule: trap.text --> `text.get(from, to)` gives an `Option![str]` instead, `None` where `[from..to]` would stop the program; `text.is_char_boundary(i)` tells whether `i` is the start of a character or the end, and `text.char_start(i)` gives the start of the character that holds byte `i` (the end, past it). <!-- rule: type.text_cut -->
  - **Numbers from text**: `T.from_str(text)` reads a value of the number type `T` from all of `text`, as a `Result![T, core.ParseError]`. Every fixed-width integer (`i1..i512`, `u1..u512`, `isize`, `usize`), `bigint`, and the numerator and denominator of a `bigrat` (`"3/4"`, `"-2"`) are decimal with an optional `+` or `-`; `f32` and `f64` also take a fraction, an exponent, `inf`, and `nan`; `bigfloat.from_str(text, digits)` rounds to `digits` decimal digits. The error is `Empty` (nothing, or only a sign), `InvalidDigit`, `OutOfRange` (the value does not fit `T`), or `ZeroDenominator`. Every number type fits the interface `core.FromStr`, whose function `from_str(text: str) -> Result![Self, core.ParseError]` any type may have, so generic code reads any `T: core.FromStr` with `T.from_str(text)`. A type parameter without that bound has no `from_str` (`S0030`). The width of `isize` and `usize` is the target's. <!-- rule: type.from_str -->
  - `n as char` with a number that no character has, such as `0xD800` or one above `0x10FFFF` (`RT0021`). <!-- rule: trap.char -->
  - A `RefCell` lent in conflict (`RT0013`). <!-- rule: trap.refcell -->
- **Stopping on purpose**: `panic(message)` stops the program (`RT0014`). It never returns, so a path may end with it, and it fits where a value of any type is needed: `None => panic("no port")`. <!-- rule: trap.panic -->
- **`assert(condition)`** stops the program when the condition is false (`RT0015`). The message quotes the condition and, for a comparison, shows both values. `assert(condition, msg: text)` adds a text, which is computed only when the condition is false. Asserts are part of every build, also with `-O3`. <!-- rule: trap.assert -->
- **Overflow**: when the result of `+`, `-`, `*`, `/`, `**`, unary `-`, or a compound assignment such as `+=` does not fit its fixed-width integer type, the program stops (`RT0016`). `slangc run`, `slangc test`, `-O0`, and `--overflow-checks` check this. Builds with `-O1` to `-O3` do not: there the result wraps, keeping the low bits. No program may count on either. `<<` drops bits by definition and is never checked. A constant that does not fit is an error (`S0004`). <!-- rule: trap.overflow -->
- **Saying what overflow means**: every fixed-width integer has methods that behave the same in every build. `a.checked_add(b)`, `checked_sub`, `checked_mul`, `checked_div`, and `checked_neg` return an `Option`, with `None` when the result does not fit or the divisor is zero. `wrapping_add`, `wrapping_sub`, `wrapping_mul`, and `wrapping_neg` keep the low bits, for hashes and random numbers. `x.checked_as![u8]()` converts to another integer type or to `char`, with `None` when the value does not fit, where `x as u8` drops the high bits. <!-- rule: number.methods -->
- **Counting bits**: `x.trailing_zeros()`, `x.leading_zeros()` and `x.count_ones()` count the zero bits below the lowest one, the zero bits above the highest one, and the bits that are one, of all the bits of the type; the result has the type of `x`. A zero has as many trailing and leading zeros as its type has bits. <!-- rule: number.bits -->
- **Subscripts**: arrays, slices, and texts take `[index]` and `[from..to]`, and other types what their operators say (`S0013`). An index is an integer of any type. An open end is 0 or the length: `x[..]`, `x[2..]`, `x[..5]`. Like fields and methods, the brackets look through one pointer: `p[0]` is `p.*[0]`. <!-- rule: type.index -->
- **Places of a type**: `x[k]` is the place that `op [](self: *Self, key: K) -> *V` returns. It can be read, lent, and, with `op []mut(self: *mut Self, key: K) -> *mut V`, changed. `x[from..to]` is the slice that `op [..](self: *Self, from: usize, to: usize)` returns, or `op [..]mut` where a `[]mut T` is needed; an open end is 0 or `x.len()`. The compiler calls the operator for changes only where the place is assigned to, lent with `.&mut`, or given to a method that changes it. Without that operator, what is in the value can only be read (`S0005`). <!-- rule: op.place -->
- **Looking inside**: `op deref(self: *Self) -> *T` says what `x.*` is, and `op deref_mut(self: *mut Self) -> *mut T` allows to change it. `x.name`, `x.method()`, and `x[k]` mean what is inside when the type itself has no such member that can be used here. This goes one step, and never happens for a value as a whole: an `Owned![i64]` is no `i64`. <!-- rule: op.deref -->
- **Loops**: `for x <- v` goes through what `op iter(self: *Self) -> I` returns, if the type of `v` has it, and otherwise through `v[..]`. The loop calls `I`'s `next(self: *mut Self) -> Option![T]` before each round and is over at the first `None`. A value that has a public `next` itself can stand there too; a variable is lent `*mut` and goes on where it stopped. When `T` is a pointer `*E`, `x` stands for the `E` in its place, as in a loop over a slice; any other `T` belongs to the round. With two names, the first is the number of the round, or, when `T` is a pair, the names stand for its two parts: `for key, value <- map`. Pointers and `op deref` are followed, as for `[]`. Until the loop is over, `v` is lent (`S0042`). <!-- rule: op.iter -->
- **Loops that take**: `for x <- move v` moves `v` into the loop (`S0012` afterwards), and each `x` belongs to its round, which can move it on. This goes for arrays, and for types with `op iter_move(self: Self) -> I`, where `I` has a `next` as above. Elements that the loop leaves, by `break` or otherwise, are destroyed with `I`. For a type without this operator, the elements are lent as without `move`. <!-- rule: op.iter_move -->
- **Names**: a function of the program may have the name of a C function, such as `free`; the two do not meet. <!-- rule: function.c_names accept-only -->
- **Generic enum variants**: `Result.Ok(v)` takes its type arguments from the expected type (a `return`, an annotated binding, a parameter). Without one, write them out: `Result![i64, str].Ok(v)` (`S0022`). Variants are also reachable through a type alias: `type Res = Result![i64, str];` then `Res.Ok(v)`. <!-- rule: generic.infer -->

---

## 5. Unified Control Flow, Labels, `yield` & `with`-Style `Drop`

### Conditionals & `match`
- Headers require **no parentheses**: `if cond { ... } else if other { ... } else { ... }`. <!-- rule: flow.if accept-only --> Each further branch is `else if`, and `else` alone ends the chain. <!-- rule: flow.else_if -->
- `match` arms are exhaustive: `bool` and enums need an arm for every value or variant, a `Union![...]` an arm for every member type (an interface arm covers the members that fit), and other types, `Any` among them, a `_` arm. A missing value and an arm that can never be reached are errors (`S0033`). <!-- rule: match.exhaustive -->
- Patterns may be integers (also negative, of any width, and `bigint`), `char`, `str`, and `bool` literals. A pattern must fit the type of the matched value (`S0027`). <!-- rule: match.pattern -->
- Variant payload patterns are names or `_` (`Some(x)`, `Pair(_, b)`); literal or nested payload patterns such as `Some(3)` are rejected (`S0027`). <!-- rule: match.payload -->
- Any `if`/`else`, `match`, `region`, or freestanding `{ ... }` block can produce a value via `yield`:

```slang
fun name_sign(x: i64) -> str {
    const label = if x > 0 { yield "pos"; } else { yield "non-pos"; };
    return label;
}
```

### Every Exit Has a Value
The language has no exceptions, so a declared type is a promise that every way out keeps:
- A function with a return type ends every path in a `return` of a value of that type. Reaching the closing `}` is an error (`S0032`), as is `return;` or a value of another type (`S0010`). A path that never ends (`for { ... }` without `break`) needs no `return`. <!-- rule: flow.return -->
- A block, `if`, or `match` used as a value yields on every path (`S0032`), always the same type (`S0010`). An `if` used as a value therefore needs an `else`. <!-- rule: flow.yield -->
- `yield` ends the innermost block, `if`, `match`, or `region`. One that stands as a statement has nowhere to put a value, so yielding one there is an error (`S0048`); label the construct that takes it. <!-- rule: flow.yield_unused -->
- `break` and `continue` belong to a loop around them, and a label to a construct around it (`S0011`). <!-- rule: flow.jump -->
- `yield` outside such a block is an error (`S0011`). <!-- rule: flow.yield_outside -->
- A function without a return type returns no value: `return;` is allowed and optional at the end, `return expression;` is an error, and so is using a call to it as a value (`S0010`). <!-- rule: flow.no_value -->
- `main` takes no parameters and returns nothing, `i32`, `i64`, or `Result![(), E]`; anything else is an error (`S0036`). An `Err` is printed to `stderr` and ends the program with status 1. <!-- rule: fun.main -->
- An error that a function can meet belongs in its type: `Result![T, E]` or `Option![T]`.
- **Parameters** are declared in this order: those without a default, then those with one (`P0014`).
- A call passes an argument for every parameter that has no default value (`S0016`), and only functions can be called (`S0013`). <!-- rule: fun.call -->
- A default is computed for each call that leaves the argument out, with the names that the function sees, not its caller. <!-- rule: fun.defaults -->
- **A default may read the parameters before it**, also `self`, and its value then holds no references: `fun part(s: str, to: usize = s.len())`. It cannot change or move them. Its own parameter and later ones are an error (`S0059`), and a value that could refer to a parameter is one too (`S0041`). The arguments that the call gives are computed first, as written, then the missing defaults from left to right, each once. In a default as in the body, a parameter comes before a constant or function of the same name. <!-- rule: fun.defaults_params -->
- **Arguments by name**: in `log("started", level: 2)`, the first argument is found by its place and the second by its name. A parameter with a default is only given by name (`S0016`), so a call always says which one it means. The others may be named too. Names come last, and each is a parameter of the function and used once (`S0056`). <!-- rule: fun.names -->
- **Any number of values**: a function takes a slice, and a call gives a list, `sum([1, 2, 3])`, or a slice that exists, `sum(values)`. Neither copies to the heap. With a default, `fun sum(xs: []i64 = [])`, the slice is given by name. A `...` before a parameter or an argument is an error (`P0017`). <!-- rule: fun.list -->
- A function used as a value has only the types of its parameters: `fun(i64, i64) -> i64`. A call through it passes every argument by its place. Closures and the methods that a bound promises are called this way too. They declare no defaults, and an `extern` function does not either (`P0016`). <!-- rule: fun.value -->
- A call takes one option, the region in which the function puts what it allocates: `f@(region: r)(...)`. Any other name is an error, and so is giving it twice (`S0050`). <!-- rule: fun.options -->
- **Constructors**: `Type(args)` runs the type's `new`. It has no other spelling: `Type.new(args)` is an error (`S0046`). A type without `new` takes no arguments (`S0016`); `Type.{ field: value }` names its fields. <!-- rule: fun.constructor -->
- **Methods outside the body**: `fun Point.norm(self: *Self) -> f64 { ... }` gives `Point` a method, from any file of the module that declares `Point`. A generic type names its parameters, which may get bounds that only this method needs: `fun Vec![T: Ord].sort(self: *mut Self)` can be called when the elements can be ordered (`S0008` otherwise). `new` and `drop` stay in the body, and other modules write functions instead (`S0049`). A method's name exists once, wherever it is written (`S0001`). <!-- rule: fun.outside -->
- `?` returns the failure from the current function, which must fail the same way: an `Option`, or a `Result` with the same error type (`S0018`). Convert a different error first: `read().map_err(...)?`. <!-- rule: result.try -->
- Every value is used. A statement that only computes one, such as a call of a function with a result, is an error (`S0037`); `_ = f();` discards it on purpose. This also holds for the value behind a `?` and the result of a `wait`. The exceptions are `cor f();`, which starts a task that nobody waits for, and `dbg(x);`. <!-- rule: result.unused -->

### Unified `for` Loops (`then` / `finally`)
All looping forms consolidate cleanly under `for` (no `while` or `in` keyword):
1. Infinite: `for { ... }`
2. Condition: `for cond { ... }`
3. Range / iterator / channel: `for item <- items { ... }` (and optional index `for idx, item <- items { ... }`), where `items` is an array, a slice, a channel, or a value of a type with `op [..]`, `op iter` or `next`. `for i <- a..b` counts from `a` up to, but not including, `b`, both of the same fixed-width integer type; when `a` is at or past `b` it does not run. `for _ <- 0..n` repeats `n` times. <!-- rule: flow.for_range --> `for i <- (a..b).by(s)` counts in steps of `s`, down when `s` is negative: `(10..0).by(-1)` gives 10 to 1. A step that points away from the end runs nothing, and a step of 0 is an error (`S0064`) or, when only known while running, stops the program (`RT0022`). <!-- rule: flow.range_step -->
4. C-style 3-clause: `for var i = 0; i < n; i += 1 { ... }` <!-- rule: flow.for_clauses accept-only -->

Optional post-loop clauses execute cleanly in deterministic order:
- `then { ... }`: runs **only** if the loop terminated normally without `break` or `return` (with access to loop-header state when exited cleanly). <!-- rule: flow.then accept-only -->
- `finally { ... }`: **always** runs when control leaves the loop (normal completion, `break`, `return`, or coroutine unwind), **before** loop-scoped values drop and before enclosing function cleanup. <!-- rule: flow.finally accept-only -->

### Uniform `:label` Prefixes
Any control construct can be labeled via a leading `:label`:
- `:outer for row <- grid { ... break :outer; }`
- `:pick if a { ... yield :pick 1; } else { yield :pick 2; }`
- `:io { const f = File.open(path)?; ... yield :io f.read_all()?; }`
- `:m match tag { ... }` and `:arena region r { ... }`

### `Drop`-Driven `{}` Scopes (No `defer` Keyword)
There is **no `defer` keyword**. Any type implementing the compiler-recognized `Drop` interface (`fun drop(self: *mut Self)`) runs deterministically in reverse declaration order on **every exit** from its enclosing `{ ... }` block (fallthrough, `yield`, `break`, `continue`, `return`, `?`, or coroutine cancellation):

- **Python `with`-style scoping**: Freestanding `{ ... }` or `:lbl { ... }` blocks isolate resources tightly so file handles, locks, and `Region` arenas drop cleanly before continuing. <!-- rule: drop.scope accept-only -->
- **Prelude `drop`**: Early destruction uses the stdlib prelude inline function `fun drop![T: Drop](val: move T) {}`. Trivial value types (integers, raw `*T` pointers) fail at compile time if passed to `drop(...)`, while user-defined move-only resources run their destructor immediately without needing a keyword. <!-- rule: drop.call -->
- **Ad-hoc cleanup**: Raw C FFI handles and one-off rollbacks use stdlib `ScopeGuard` (`const _guard = guard(fun[...]() { ... });`).
- **Destruction is structural**: a struct's own `drop` runs first, then its fields are destroyed in declaration order. Enums, tuples, arrays, and unions destroy the members they hold. A `drop` method must not forward to its fields, and calling `x.drop()` directly is rejected (`S0026`). <!-- rule: drop.structural -->
- **Temporaries**: a value that nothing takes over is destroyed when its statement ends (a condition's temporaries: once the condition is evaluated). `var p = make().&;` keeps the pointee alive until `p`'s block ends. <!-- rule: drop.temporary accept-only -->

### Ownership & `move`
A value whose type needs destruction has exactly one owner. Ownership moves as follows:

| Use of an owning local `x` | Effect |
|---|---|
| `return x;`, `yield x;`, or `x` inside a variant, struct, tuple, or array literal that is returned or yielded | Moves `x` implicitly. |
| Any other by-value use: passing `x` to a function, assigning or storing it, sending it on a channel, `x?` | Needs `move x`, otherwise `S0023`. <!-- rule: move.needed --> |
| `x.&`, field access, operators, formatting, `match x` | Borrows; `x` keeps ownership. |

- `bigint`, `bigrat`, and `bigfloat` behave as plain numbers, and `Chan![T]`, function values, and `Any` are shared handles: using them by value duplicates them instead of requiring `move`. <!-- rule: move.shared accept-only -->
- A value reached through a field, element, pointer, or borrowed binding cannot be moved out (`S0024`): borrow it with `.&`, or replace the whole value. `ptr_read`/`ptr_write` are the unchecked escape hatch. <!-- rule: move.borrowed -->
- Using a binding that may have been moved, on any path, is an error (`S0012`). Assigning a new value makes it usable again; the old value, if still owned, is destroyed first. <!-- rule: move.use_after -->
- `match` on a fresh value or on `move x` hands the payload to the arm: bound payloads belong to their bindings, unnamed ones are destroyed when the arm ends. `match x` on a variable only borrows: its bindings refer to `x`'s payload and cannot be moved out. <!-- rule: move.match -->
- Function parameters own their argument. <!-- rule: move.parameter accept-only -->
- Copies of a function value share one environment, destroyed with the last copy, so a closure may outlive the function that created it. One that captures a reference follows the rules below. <!-- rule: fun.environment accept-only -->
- Copies of an `Any` share its content in the same way. Values that can only be moved do not fit in it (`S0025`); use `Union![...]`. <!-- rule: any.copy -->
- Moving an owned value out of a `region` block copies what it owns into the destination's memory (`yield`, `return`, `?`, and assignment to an outer variable). `str` never owns its bytes. `f"..."` gives a `String`, which takes its memory from the active region or else the heap and is destroyed with its owner. Formatting straight into `print`, `println`, or `buf.write_str` builds no string. <!-- rule: region.move_out accept-only -->
- `cor` starts a call of a function, a method, or a function value. Calls that the compiler provides itself, such as `println(...)` and `String(...)`, run in place and cannot be started (`S0013`). <!-- rule: coro.spawn -->
- A bare `cor f(...);` statement runs the task detached. A `Task![T]` that is kept and then dropped un-awaited is cancelled.

### References (`*T`, `*mut T`, `[]T`, `str`)

A reference does not own what it points to. The compiler checks each function on its own, and at a call looks only at the callee's signature:

- **A reference cannot outlive its target** (`S0041`). Returning a reference to a local or a temporary, storing one through a pointer the caller gave, or using one after its target's block or statement ended is an error. `const v: str = f"..."` refers to a `String` that ends with the statement; keep the `String` in a variable and lend it instead. The temporaries of a `yield` end with it, before its block's value is used, so a block cannot yield a view of a value made for the `yield`. Array temporaries without a destructor last until the function returns. <!-- rule: ref.outlive -->
- **While a reference is still used, its target cannot change** (`S0042`). Assigning, moving, or lending a variable as `*mut` ends every other reference to it; using it in any way ends a `*mut` reference to it. A value has any number of `*T`, or one `*mut T`, at a time. So a `Vec` cannot change while a pointer from `get` is still used, and one call cannot get both `x.&mut` and `x.&` (it may read `x` while computing its other arguments: `v.push(v.len())`). Handing on a `*mut` you hold ends what was derived from it. Values that are used together, such as the parts of a literal, must all still be valid when the last one is made; a `for` loop uses the slice it goes through until its last round, so nothing can take the elements away, though one of them can be replaced. Changing something through a `*mut` or `[]mut`, as in `p.name = x`, ends the references that can lead to what is replaced, by their types. <!-- rule: ref.change -->
- **Signatures**: a returned reference may point into any argument, the method's object included, whose type has a place for what it points to: a `*i64` comes from a `*Vec![i64]`, but never from a `str`, so `map.get(f"k{i}")` depends only on the map. An argument can also lead there through the references that it holds, at any distance. The result then refers to what they refer to, and no longer needs the argument itself; but where a `*mut` or a type with a destructor, such as the guard of a `Mutex`, is on the way, it needs that too. A `*mut` argument that can hold references of some type may keep any argument's reference of that type. Where it holds a `T` of a type parameter, only a `T` goes there, and what a function value has captured only gets there if its result can hold it. A function that stores anything else there is an error (`S0041`), since its caller would not know: `fun keep(all: *mut Vec![str], s: *String)` cannot store `s[..]`, but could with `s: str`. Nor can it keep a `*mut T` or `[]mut T` as a `*T` or `[]T`, so `r.read(buf)` never leaves `r` with a view of `buf`: take a `*T` to keep one. A result whose type is written with type parameters alone, such as `T` or `Option![T]`, holds what was a `T` before: `v.pop()` refers to what the element did, and not to `v`. This does not hold where a function value or a method of an interface could have made the `T`. <!-- rule: ref.signature -->
- **Names in patterns and loops** (`match x { Some(v) => ... }`, `for v <- x`): a value with a destructor stays where it is, and `v` stands for it there, so `x` cannot change while `v` is used (`S0042`). Any other value is copied into `v`, so a reference to `v` ends with the arm or the iteration. <!-- rule: ref.pattern -->
- **Closures** hold the references that they capture. Calling one that captured `x.&mut` changes `x`, like any other use of a `*mut`; what an earlier call returned can then no longer be used. A closure cannot store a reference that it gets as an argument in something it captured (`S0041`), because its caller does not see what that is. <!-- rule: ref.closure -->
- **Cells**: what is stored in a `Cell`, `RefCell` or `Mutex` through a `*T`, or through a guard, must live as long as the cell is used (`S0041`). <!-- rule: ref.cell -->
- **Regions in closures**: a closure that took along a container made in a `region` block ends with that block, since the memory of the container does. <!-- rule: ref.region_closure -->
- **Coroutines** (`S0043`): a task keeps its arguments' references until it is waited for. Changing what one of them points to before that, or lending it `*mut` to a second task, is an error. Several tasks may share a `*T`. A detached coroutine and a value sent on a channel hold no references other than to constants; share through `Arc![Mutex![T]]` or send owned values. <!-- rule: ref.coroutine -->
- `wait t` is the only way to wait for a task (`t.wait()` is `S0030`). `wait t?` means `(wait t)?`, and `wait s.task` waits for the field. <!-- rule: coroutine.wait -->
- `wait` takes a task, and `<-` a channel (`S0013`). <!-- rule: coroutine.value -->
- **Graphs**: inside a `region r` block, `r.alloc(value)` moves a value into the region and returns a `*T` valid until the region ends, so nodes may point at each other, cycles included. The values are destroyed when the region ends or is reset, newest first. A value whose `drop` could see references (a struct with its own `drop` and reference fields) cannot be given to a region (`S0044`). Links that change after creation go in a `Cell`; lists of neighbours in a `RefCell`, whose `borrow()`/`borrow_mut()` guards stop the program when they conflict (`RT0013`). <!-- rule: region.graph -->
- Values that several owners change belong in a `core.Cell![T]`, which is changed through a `*Cell`. `get` is there for values that can be copied; `replace` takes any value out. Cells and `Rc` belong to one coroutine: passing one, a pointer to one, or a closure or `Any` that holds one, to `cor` or a channel is an error (`S0043`). So is passing on a function value that came as a parameter, since nothing tells what it holds. <!-- rule: share.coroutines --> `Mutex.lock` takes `*Self`, so tasks share a mutex as a `*T`. The same holds for `sync.Atomic![T: Word]`, whose operations each happen as a whole, in one order that all tasks see; `fetch_add` and `fetch_sub` exist for integers and always wrap. <!-- rule: share.atomic --> Containers keep their memory in `RawPtr` fields, which are not references: `Vec![i64]` holds none, `Vec![str]` does. <!-- rule: share.cell -->

---

## 6. Modules & Project Manifest (`slang.toml`)

`simple_lang` uses Go-style **Directory = Module** compilation without header files:

- A `slang.toml` manifest at the workspace root defines package name, toolchain edition, module search paths, and dependencies.
- Every `.sl` file in a directory shares the same module namespace; symbols are indexed across a **two-pass frontend** so functions, structs, and constants may reference each other regardless of declaration order inside the module. <!-- rule: module.order accept-only -->
- **Tests** are functions marked `@[test]` in files named `*_test.sl`. These files belong to the module of their directory, so tests reach its private names, but only `slangc test` compiles them. <!-- rule: test.files -->
  - A test has no parameters or type parameters and returns nothing or a `Result` (`S0045`). It fails when it stops, or returns an `Err`. With `@[traps("RT0010")]` it passes only if it stops with that code. <!-- rule: test.form -->
  - **`check(condition)`** and `check(condition, msg: text)` are like `assert`, with the same message, but the test goes on. A test in which a `check` did not hold fails at its end, even if it stops with the code in `@[traps]`. The compiler knows `check` only in files named `*_test.sl` (`S0045`), and a function of that name in the module comes first. <!-- rule: test.check -->
  - Each test runs in a process of its own, in the directory of its file, for 10 seconds at most. All tests run, also after a failure; with `slangc test --fail-fast` the first failure, also that of a `check`, ends them all.
- Imports form an **acyclic module DAG**; circular module imports are rejected (`M0002`). <!-- rule: module.cycle -->
- A name from `import` counts in its own file only: each file imports what it uses, and may call a module something else with `import a.b as c;`. Two imports of one file cannot share a name (`S0001`). <!-- rule: module.alias -->
- `Option`, `Result`, `Ordering`, and `FmtBuf` need no import. A declaration of the same name comes first; `core.Option`, after `import std.core;`, always means the one in `std.core`. <!-- rule: module.prelude -->
- A module sees its own names, its imports, and the built-in names. It does not see what the program that imports it declares. <!-- rule: module.own -->
- **Only `pub` names leave a module.** Functions, types, interfaces, constants, methods and fields without `pub` are private to the module, whichever of its files declares them (`S0051`). `Type.{ ... }` in another module needs every field to be `pub`, and `Type(...)` a `pub` `new`. `Type()` without arguments gives the zero value of a type that has no `new`, private fields included. The variants of a `pub` enum are public. The body of a generic function may use the private names of its own module, whoever calls it, and a private method still makes its type fit an interface. <!-- rule: module.private -->
- An import that names no module (`M0001`) is reported where it stands. <!-- rule: module.import -->
- **Builds are incremental**, without an option. `build`, `run` and `test` compile each module that the program imports on its own and keep it in a cache, which the next build uses while the module, the interfaces of what it imports, the compiler, and the options that change code stay the same. A change to the body of an ordinary function recompiles only its module; a change to a signature, a type, a generic function, or the lines below them recompiles the modules that import it as well. Optimised builds keep each module as bitcode and link them with ThinLTO, so that code is still inlined across modules. A program built from the cache behaves exactly as one built at once.
- **The cache** is `--cache-dir`, else `$SLANG_CACHE_DIR`, else `dir` in the `[cache]` table of `slang.toml` (relative to that file), else `$XDG_CACHE_HOME/slang`, else `~/.cache/slang`. It keeps at most `--cache-limit`, else `$SLANG_CACHE_LIMIT`, else `limit` in `slang.toml`, else 1 GiB (`512M`, `2G`), and drops what was used longest ago. `slangc cache` shows it, `--clean` empties it, `--trim` trims it to its limit. Deleting it is always safe.
- **Profiles**: `--profile=<name>` picks a set of options; `dev` (the default) and `release` (`-O2`, `--trace=names`) are built in. `[build]` in `slang.toml` sets `opt-level`, `target-cpu`, `trace`, `overflow-checks` and `frame-pointers` for every profile, and `[profile.<name>]` sets them for one, built in or new, which may start from another with `inherits`. The command line wins, then the profile in `slang.toml`, then `[build]`, then the built-in profile. An unknown setting, value or profile, or a profile that inherits from itself, is an error. Without `target-cpu`, `run` and `test` make code for the processor they run on and `build` for the baseline of its architecture. `--target=<triple>` makes code for another 64-bit system; with it only object files and text are written, and nothing runs or is linked.
- `slangc build --emit=obj` puts the whole program into one object file (`module.o`), which a C compiler can link with the runtime library. A `.slmod` file beside it lists the exported signatures.

---

## 7. Dynamic Sums (`Any`, `Union`), Pattern Matching, `select` & Compiler Directives

- **`Any`**: A dynamically typed value represented as `{ *SlangTypeDesc, RawPtr }` carrying a static runtime type descriptor and the value: plain data up to 8 bytes inline, anything else in a reference-counted box. Any concrete type implicitly converts to `Any`. <!-- rule: any.value accept-only -->
- **`Union![T1, T2, ...]`**: A tagged union over a fixed set of distinct types (`{ i32 tag, [max_size x i8] payload }`). Any member type `Ti` implicitly converts to `Union![T1, ...]`. <!-- rule: union.value -->
- **Type Patterns & `if const`**: `match` arms and `if const` / `if var` branches accept `x: Type` (narrowing `Any` or `Union![...]`; `_: Type` only tests the type), `s: *Shape` (a value of `Any` or a `Union![...]` member whose type fits the interface, as a `*Shape`; a `*mut Shape` cannot be taken this way, `S0027`), `x: Enum.Variant` (shorthand for single-payload variant destructuring), and `Enum.Variant(x)`. <!-- rule: match.type -->
- **Type patterns in generic code**: on a parameter written with a type parameter as its type, `x: T`, `*T` or `*mut T`, a `match` takes type patterns (`n: i64`, `s: *Shape`), a name and `_`, and no other pattern (`S0027`). Each instance keeps only the first arm whose pattern holds for its type, decided while compiling; `n: i64` binds the value itself and `s: *Shape` binds a pointer to it. The `match` needs `_` or a name as its last arm (`S0033`). In an instance for `Any` or a `Union`, the arms are tested while the program runs. `x fits Shape` on such a parameter follows from this rule. <!-- rule: match.generic -->
- **Go-style `select`**: `select { v <- ch1 { ... } ch2 <- val { ... } _ { ... } }` polls non-blocking channel receive (`v <- ch` or `v, ok <- ch`) and send (`ch <- val`) arms, executing the first ready arm or `_` default, or yielding cleanly until an arm is ready. <!-- rule: chan.select accept-only -->
- **Compiler Directives (`@[...]`)**: Attributes such as `@[inline]`, `@[noinline]`, `@[unsafe]`, `@[no_profile]`, `@[layout(c)]`, and `@[intrinsic("...")]` (lowering atomic loads/stores/RMW/CAS, fences, and region intrinsics directly to LLVM IR).

---

## 8. Warnings

A warning marks a program that is valid but probably not what was meant. It does not stop the build, except for names that are never used, and `--deny-warnings` makes it fail as an error does. Each warning says how to write the program so that it is gone.

- Warnings appear only once a program has no errors: an unused variable beside a mistake is rarely news. They concern only code that its author wrote: `std` and the packages in `slang.lock` are silent, unless their own tests run. <!-- rule: warn.after_errors -->
- **A variable that is never used** (`W0001`), which a `match`, `for` or `if const` may also declare. A name that starts with `_` is unused on purpose, for example a guard that is kept for its destructor: `const _lock = m.lock();`. Parameters are reported as `W0008`, below; the names in a capture list are not reported. <!-- rule: warn.unused -->
- **An import whose name the file never writes** (`W0002`), also counting functions that nothing calls. <!-- rule: warn.import -->
- **A declaration of the module that nothing uses**: a function, method, type or interface (`W0006`), a constant (`W0007`), or a parameter (`W0008`), when it is not `pub`. A name counts as used when the module or one of its test files writes it beside its declaration, so a function that only calls itself still counts. Fields are not reported: `==`, `<=>`, hashing and derived JSON read them where no name is written. Parameters are reported only for functions that are not `pub`, and not for `extern` functions, operators, function values, or methods that an interface or the language calls (`new`, `drop`, `next`, `fmt`, `repr`, `relocate`): something else fixes their signature. A name that starts with `_` is unused on purpose. <!-- rule: warn.unused_item -->
- **`slangc build` stops at unused names**: `W0001`, `W0002` and `W0006` to `W0008` are errors there, and warnings in `run`, `test`, `check` and the REPL, where a program is still being written. `--allow-unused` lets `build` go on. <!-- rule: warn.unused_build -->
- **A statement after one that always leaves the block** (`W0003`): `return`, `break`, `continue`, `yield`, or a call that does not return, such as `panic`. <!-- rule: warn.unreachable -->
- **A condition written only of literals** (`W0004`), such as `if true` or `for 1 < 2`. A named constant such as `if VERBOSE` is a switch and is not reported. A loop without end is written `for { ... }`. <!-- rule: warn.condition -->
- **A name in the wrong case** (`W0005`): types, interfaces, variants and type parameters are `PascalCase`, with acronyms as words (`JsonValue`); functions, variables, fields and modules `snake_case`; constants of a module `UPPER_SNAKE_CASE`. A leading `_` and a trailing `_`, as in `type_`, are kept. The names of `extern` functions follow the other language. Names with letters beyond ASCII are not checked for case. <!-- rule: warn.case -->
- **A name that mixes Cyrillic letters with Latin or Greek ones** (`W0009`), such as `pаy` with a Cyrillic `а`: it looks like another name and is not. Greek beside Latin, as in `Δt`, and Han beside kana are not reported. <!-- rule: warn.mixed_scripts -->
