# Standard Library: Ergonomics & Package Map

## 1. Language & Runtime Ergonomics

### 1.1 Program Entry Point (`main`)

A `simple_lang` executable starts at top-level `fun main` in the entry module. All of the following signatures are supported:

- `fun main()` — exits with status `0`.
- `fun main() -> i32` or `fun main() -> i64` — returns the process exit code.
- `fun main() -> Result![(), E]` (where `E: Display`) — exits `0` on `Ok(())`, or prints the error to `stderr` and exits `1` on `Err(e)`.

For native AOT builds (`slangc build`), the compiler emits a C-ABI `int main(int argc, char** argv)` startup shim that:

1. Registers CLI arguments (`slang_rt_set_args(argc, argv)`) for `std.env.args()`.
2. Initializes the M:N coroutine scheduler, `epoll` netpoller, and optional `--count` telemetry.
3. Invokes `__slang_main()`, handles any `Result.Err` exit status, flushes `stdout`/`stderr`, and runs `atexit` profile dumps.

---

### 1.2 Constructors & Safe Zero-Initialization

`simple_lang` keeps `:` for explicit type annotations (`var v: Vec![i28];`).

- **Type Constructors (`Type(args...)`)**: calling a type (`Vec![i64](cap: 1024)`, `BufReader(f)`, `HashMap![str, i64]()`) runs its `new`. A type has a `new` when its values must start in a special way.
- **Default Parameter Values**: Function and method parameters may specify default values (`fun new(cap: usize = 0) -> Self`), which a call leaves out or gives by name: `Vec![i64]()` or `Vec![i64](cap: 1024)`. See [calls](../reference/control_flow_and_ownership.md#every-exit-has-a-value).
- **Zero values**: `var v: Vec![i64];` and `Vec![i64]()` mean the same. A type without `new` starts as all zero. Types with no sensible start (`*T`, functions, `Task`, `fs.File`) are rejected (`S0020`); wrap them in `Option![T]`, which starts as `None`.

---

### 1.3 Tuples & Standalone Inferred Anonymous Structs

First-class tuples and standalone anonymous structural structs eliminate boilerplate for multiple return values and ad-hoc bundles:

- **Tuples**:
  - Type syntax: `(A, B)`, `(i64, str, bool)`, and unit `()`.
  - Literal syntax: `(10, "ok")`, `(sum, count)`.
  - Positional field access: `pair.0`, `pair.1`.
  - Destructuring bindings: `const (host, port) = parse_addr(s)?;` and `var (ok, n) = try_read();`.
- **Standalone Anonymous Structural Structs**:
  - `.{ id: 1, tag: "alpha" }` infers its own structural type `{ id: i64, tag: str }` when no named target type is expected, while still coercing cleanly when a matching named struct type is expected.

---

### 1.4 First-Class Functions & Capturing Nested Functions

Functions are first-class values with unified type `fun(A, B) -> R`, represented at runtime as `{ fn_ptr, env_ptr }` (`env_ptr` is null when no state is captured):

- **Top-level functions** can be passed directly as `fun(A) -> R` values.
- **Nested named functions** inside any block may optionally capture enclosing locals using `[captureList]` before `(`:
  - Non-capturing nested helper: `fun clamp(x: i64) -> i64 { ... }`
  - Capturing nested helper: `fun add_scaled[scale, bias](x: i64) -> i64 { return x * scale + bias; }`
  - Generic parameters use `![T]` *after* the identifier (`fun id![T](x: T) -> T`), so `fun name[...]` vs `fun name![...]` vs `fun[...](...)` are completely LL(1) unambiguous.
- **Anonymous closures**: Empty `[]` is optional for non-capturing closures:
  - Capturing: `fun[x, move y](a: i32) -> i32 { return a + x; }`
  - Non-capturing: `fun(a: i32) -> i32 { return a * 2; }`

---

### 1.5 Concise & Anonymous Sized Regions & Returning Coroutines (`Task![T]`)

Regions support optional names and an optional number of bytes to reserve, which may be known only at run time:

```slang run
fun main() {
    const n = 4;
    var pool = Region();
    region { println(f"anonymous, default capacity"); }
    region big(cap: 65_536) { println(f"64 KiB at first"); }
    region scratch { println(f"named"); }
    region scratch(cap: n * 1024) { println(f"size known at run time"); }
    region r(from: pool.&mut) { println(f"a stored Region, which keeps its memory"); }
}
```

A container or `String` constructed directly in a region block lives in that region. Other calls use the heap unless given one: `json.parse@(region: active_region())(src)`, or `@(region: r)` for a `Region` handle. Exiting the block reclaims the entire arena in $O(1)$.

**Coroutines Returning Values**: `const t = cor work(x);` returns a `Task![T]`, and `const val = wait t;` moves `T` directly into the parent coroutine without needing an extra channel. Moving (`move`) in `simple_lang` is always an $O(1)$ shallow handle transfer (e.g., a 24-byte `Vec` header).

---

### 1.6 Multi-Channel `select` & Unified `if const`

Go-style `select` awaits multiple channel operations (without `=>` arrows) and optionally falls through to a non-blocking default arm `_`:

```slang
fun serve(jobs: Chan![str], out: Chan![i64], ticks: Chan![bool]) {
    var count = 0;
    for {
        select {
            const job <- jobs { println(job); }
            out <- count { count += 1; }
            const _ <- ticks { count = 0; }
            _ { println("idle"); } // optional: taken when no channel is ready
        }
    }
}
```

Conditional pattern matching uses unified `if const <pattern> = expr` (matching `match` arms), plus a single-payload shorthand `x: Enum.Variant` for 1-field enum variants:

```slang
import std.json;
enum Msg { Pair(i64, i64), Quit }

fun show(doc: *json.JsonValue, msg: Msg, value: Any) {
    if const json.JsonValue.Array(items) = doc.* { println(f"{items.len()} items"); }
    if const Msg.Pair(a, b) = msg { println(f"{a} and {b}"); }
    if const s: str = value { println(s); }
}
```

---

### 1.7 Compiler Directives (`@[...]`)

Compiler directives use `@[...]` (leaving bare `@` and `@(...)` free for call options and future syntax):

- `@[inline]` / `@[noinline]` — optimization hint on `fun`.
- `@[intrinsic("name")]` — binds a `std` declaration to a compiler/LLVM intrinsic (e.g., `region_alloc_bytes`, `atomic_load`, `atomic_swap`).
- `@[unsafe]` — marks a function permitted to use the raw memory builtins, use a `RawPtr`, cast to pointers, or call `extern "C"` functions (`S0038`). Its author guarantees that it is correct; any code may call it.
- `@[no_profile]` — excludes a hot runtime/helper function from `--instrument-functions` entry/exit tracing.
- `@[layout(C)]` — keeps the written field order, as C does, for structs that cross to C.

---

### 1.8 Formatting (`Display`) & `Repr` (No Double Underscores)

Every type can opt into user-facing formatting and/or valid-code representation without double-underscore method names:

```slang
pub interface Display {
    fun fmt(self: *Self, buf: *mut FmtBuf);
}

pub interface Repr {
    fun repr(self: *Self, buf: *mut FmtBuf);
}
```

- **Without either method**, a value has two forms of its own:
  - `{x}` is short and for people: `Point.{ x: 10, y: 20 }`, `Option.Some(42)`, `[1, 2]`, `{"a": 1}`. An `Rc`, an `Owned`, a guard, and a pointer show the value that they refer to.
  - `{x:r}` is code that makes an equal value: `app.Point.{ x: 10, y: 20 }`, `Option![i64].Some(42)`, `collections.Vec![i64].from([1, 2])`, `collections.HashMap![str, i64].from([("a", 1)])`, `core.Rc![i64](5)`, `String("a")`. It names types as a program does that imports their module. <!-- rule: fmt.repr accept-only -->
- **With them**, `{x}` calls `fmt`, also where the value is part of another one, and `{x:r}` calls `repr`. A type with only `repr` shows that in both.
- **Containers of your own** write their elements with `buf.write_part(element.&)` in `fmt`, and with `buf.write_code(element.&)` in `repr`. `type_name![T]()` is the name of a type in code. <!-- rule: fmt.container accept-only -->

```slang run
struct Pair![T] {
    left: T;
    right: T;

    fun fmt(self: *Self, buf: *mut FmtBuf) {
        buf.write_part(self.left.&);
        buf.write_str(" & ");
        buf.write_part(self.right.&);
    }
}

fun main() {
    const pair = Pair![str].{ left: "salt", right: "pepper" };
    println(f"{pair} or {pair:r}");
}
```

```text output
"salt" & "pepper" or Pair![str].{ left: "salt", right: "pepper" }
```

- **Printing & Format Strings**:
  - Builtins: `print(val)`, `println(val)`, `eprint(val)`, `eprintln(val)`, and `dbg(expr)`, which prints `[dbg]` and the value to `stderr` and returns it.
  - Format strings `f"..."`: `{x}`, `{x:r}`, `{x:p}` for an address and the value there, and [specifiers](../reference/lexical.md#2-lexical-structure-implemented-today) such as `{x:x}`, `{x:.2f}`, and `{n:z}`. `f"..."` gives an owned `String`, allocated in the active `Region` or else on the heap.
  - `FmtBuf` is what `fmt` and `repr` write into, with `write_str`, `write_char`, `write_part`, and `write_code`. `f"..."`, `print`, and `fmt` methods that call each other all append to one buffer, so no text is made to be copied.
- **`String`** is a struct of `std.core`, known everywhere without an import. It holds an address, a length, a capacity, and the region it belongs to, and takes no memory while it is empty. `String(text)` copies a text and `String(cap: n)` takes memory in advance. Its methods are `len`, `cap`, `is_empty`, `extend(...parts: str)`, `concat(...parts: str) -> String`, `append(other: String)`, `push_char`, `reserve` (room for so many more bytes), and `clear`; `s[..]` or `s as str` lends its text, and `s as []u8` its bytes.

---

### 1.9 Multi-Module Resolution & `slang.lock`

Import paths resolve in three deterministic stages:

1. **`std.*`** — resolved from `--std-path`, `SLANG_STD_PATH`, or the `std` that belongs to `slangc`: `lib/slang/std` beside the `bin` of an installed one.
2. **Project-local modules** — resolved relative to `slang.toml` `[package] entry` and `[paths] roots`.
3. **Third-party packages** — matched by top-level package name in `slang.lock` (TOML) after verifying presence in `slang.toml` `[dependencies]`:

```toml
# slang.lock — generated by an external package manager, read by slangc
version = 1

[[package]]
name = "acme_crypto"
version = "0.4.1"
root = ".slang/vendor/acme_crypto-0.4.1/src"
deps = []
```

---

## 2. Standard Library Package Map

| Package | Responsibility |
| --- | --- |
| `std.core` | `Option![T]`, `Result![T, E]`, `Any`, `Union![...]`, `Drop`, `ScopeGuard`, `Eq`, `Ord`, `Hash`, `Display`, `Format`, `Repr`, `FromStr` and `ParseError` (`i64.from_str("42")` and the same for every number type), `Owned`, `Cell`, `Rc` |
| `std.collections` | `Vec![T]`, `List`, `HashMap![K, V]`, `HashSet![T]`, `Deque![T]`, `BinaryHeap![T]`, `ByteBuf`, `sort`, `sort_by`, `sort_by_key`, `sort_unstable`, `sort_unstable_by`, `sort_unstable_by_key`, `copy_of` |
| `std.io` | `Reader`, `Writer`, `Seeker`, `Closer`, `SeekFrom`, `IoError`, `BufReader`, `BufWriter`, `MemWriter`, `Cursor`, `write_fully`, `pipe`, `PipeReader`, `PipeWriter`, `stdin`/`stdout`/`stderr` |
| `std.env` | `arg(i)`, `args_count()`, `get(name)`, `cwd()` |
| `std.sync` | `Arc![T]`, `Atomic![T]`, `Mutex![T]`, `MutexGuard![T]`, `RwLock![T]`, `Semaphore`, `WaitGroup` |
| `std.fs` | `File`, `Mapping`, `OpenOptions`, `Permissions`, `Metadata`, `rename`, `remove`, `create_dir`, `remove_dir`, `set_permissions`, `read_all`, `write_all`, `append_all`, `edit_atomic` |
| `std.target` | What the program is compiled for: `POINTER_BITS`, `VECTOR_BYTES`, `CACHE_LINE_BYTES`, `IS_LITTLE_ENDIAN` |
| `std.c` | C's integer types for `extern "C"` declarations: `Char`, `Short`, `Int`, `Long`, `LongLong` and `UShort`, `UInt`, `ULong`, `ULongLong` |
| `std.testing` | `temp_dir()`: a directory for one test, removed by `slangc test` |
| `std.time` | `Duration` and its units (`nanos` … `hours`), `Instant` for measuring, `Timestamp` in UTC, `Date`, `DateTime`, `Weekday`, `Zone` (`utc`, `fixed`, `local`, `load`, `posix`), `Local`, `Format`, `ParseError` |
| `std.random` | `Random`: ChaCha8, from the system (`Random()`) or a seed (`Random.seeded(42)`); `u64`, `below`, `between`, `fraction`, `chance`, `fill`, `shuffle`, `pick`, `numbers` |
| `std.process` | `run`, `start`, `Child`, `Stream`, `Status`, `Output`, `ProcessError` for other programs; `stop_requests`, `StopRequest`, `exit`, `set_exit_wait`, `ExitDetail`, `id`, `cpu_time` for this one |
| `std.json` | Region-backed `JsonValue` DOM (`parse`, `parse_reader`, `encode`, `encode_pretty`, `encode_writer`) + streaming `JsonReader![R]` / `JsonWriter![W]` |
| `std.net` (not yet available) | `SocketAddr`, `TcpListener`, `TcpStream`, `UdpSocket` (non-blocking `epoll`-integrated) |
| `std.crypto` | SHA-256, SHA-384, SHA-512, HMAC, HKDF, AES-128-GCM, ChaCha20-Poly1305, X25519 and Ed25519, written in simple_lang |
| `std.tls` (not yet available) | Pure-`simple_lang` TLS 1.3 record layer + handshake + ALPN (`h2`/`h3`) + pinned/self-signed certs |
| `std.quic` (not yet available) | Pure-`simple_lang` QUIC v1 transport over UDP (`QuicConn`, `QuicStream`, flow control, ACK/loss recovery) |
| `std.http` (not yet available) | Unified HTTP/2 (`h2` + `h2c`, HPACK) & HTTP/3 (`h3`, QPACK) `Client`, `Server`, `Request`, `Response`, `Headers`, `Status`, `Body` |

---
