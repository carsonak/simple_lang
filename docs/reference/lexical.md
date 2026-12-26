# Language Reference: Philosophy & Lexical Structure

## 1. Design Philosophy

`simple_lang` aims to feel like a **faster, deterministic Go** without stop-the-world garbage collection barriers:

- **No Tracing GC**: Zero write barriers, zero GC safepoint pauses on LLVM IR, and full optimization freedom (`noalias`, `dereferenceable`, SROA, vectorization).
- **Predictable Safety**: Isolated-by-default value semantics, compiler-checked exclusive/shared `Region` arenas with generational fat pointers, deterministic `Drop`-driven scopes, and call-site stackless coroutines (`cor`).
- **Bootstrap-First Simplicity**: An unambiguous LL(1)/Pratt grammar ([simple_lang.g4](../simple_lang.g4) and [simple_lang_lexer.g4](../simple_lang_lexer.g4)), required semicolons on statements, explicit `Option![T]`/`Result![T, E]` error values (zero C++/Go exceptions), and a small compiler surface suitable for self-hosting.

---

## 2. Lexical Structure (Implemented Today)

- **Nesting**: blocks, expressions, types and patterns stand inside each other at most 1,000 levels deep; each operator of a chain such as `a + b + c` is a level (`P0019`). <!-- rule: lex.nesting -->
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
  - Every value can stand in a format string. A type with a `fmt` method shows what that writes. Other structs and enums show their parts, `Point.{ x: 1, y: 2 }` and `Option.Some(3)`, and tuples, arrays, slices, and collections show their elements: `(1, 'a')`, `[1, 2]`, `{"a": 1}` for a `HashMap`. Text inside another value has quotes. An `Any` or `Union![...]` shows what it holds; a function, task, channel, or lock shows its type. <!-- rule: format.value accept-only -->
  - **As code**: `{x:r}` shows a value as a program writes it, with whole type names, so that it can be pasted into one: `collections.Vec![i64].from([1, 2])`, `String("a")`, `core.Rc![i64](5)`. A type with a `repr` method shows what that writes; one with private fields or a `RawPtr` needs one, since other code cannot write its fields. <!-- rule: format.code accept-only -->
  - **Pointers**: a pointer, and a type with `op deref` such as `Rc`, `Owned`, or a guard, shows the value that it refers to. `{x:p}` puts the address in front: `0x7ffd3a10 -> 5`. Inside another value, a pointer whose value may lead back to itself, such as `next: *Node` in a `Node`, shows only the address, so printing always ends. A `*T` of an interface and a `RawPtr` always show the address. <!-- rule: format.pointer accept-only -->
  - A specifier is `[[fill]align][sign][#][0][width][.precision][letter]`. All parts are optional, and it must fit the type (`S0058`): <!-- rule: format.fit -->
    - `align` is `<`, `>`, or `^`, and `fill` is the character before it (a space when left out). Every value takes a `width`, up to 65535, counted in characters. Numbers go to the right of it, other values to the left.
    - `sign` is `+` or a space, which stands before numbers from zero up. `0` puts zeros between the sign and the number. `#` adds `0x`, `0X`, `0b`, `0o`, or `0z`. A negative number in another base has a minus sign: `{-255:x}` is `-ff`.
    - `precision` is the number of digits after the point, for `f32`, `f64`, and `bigfloat`. Without a letter it means `f`.
    - The letters are `d`, `x`, `X`, `b`, `o`, and `z` (base 62) for integers, `f`, `e`, `E`, and `g` for numbers with a fraction (`g` only for `f32` and `f64`), `s` for text, `p` for pointers, and `r` for every value. With `g`, the precision is the number of significant digits, 6 when left out: `{1234567.89:.6g}` is `1.23457e+06`.
    - Without a letter and a precision, `f32` and `f64` show the fewest digits that read back as the same number: `0.1`, `123456789.125`, and `0.30000000000000004` for `0.1 + 0.2`, which is not equal to `0.3`. Below 0.0001 and from 10^16 up they have an exponent: `1e-05`, `1e+16`. A whole number has no point, `3`, but `3.0` inside another value and as code. <!-- rule: format.float accept-only -->
  - Text for stdout is collected. It is written when there is much of it, when the program ends or stops with an error, before something goes to stderr, when `main` ends while coroutines still run, and before stdin is read; on a terminal, at the end of each call. The text of one call stays together, whichever coroutines print. When it cannot be written, the program stops (`RT0018`). <!-- rule: output.buffer -->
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
