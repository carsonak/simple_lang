# `simple_lang` Standard Library & Ergonomics Design (`std`)

> [!NOTE]
> This document defines the user-facing language ergonomics, module/lockfile resolution, formatting/constructor rules, and pure-`simple_lang` standard library (`std.*`) interfaces designed ahead of compiler implementation.

---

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
- **Default Parameter Values**: Function and method parameters may specify default values (`fun new(cap: usize = 0) -> Self`), which a call leaves out or gives by name: `Vec![i64]()` or `Vec![i64](cap: 1024)`. See [calls](specification.md#every-exit-has-a-value).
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
            job <- jobs { println(job); }
            out <- count { count += 1; }
            _ <- ticks { count = 0; }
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
- `@[layout(c)]` — keeps the written field order, as C does, for structs that cross to C.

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
- **Compiler-Synthesized Default `Repr`**: Every concrete `struct` and `enum` that does not manually implement `Repr` receives a synthesized `<Type>.repr(self: *Self, buf: *mut FmtBuf)`:
  - Structs emit valid, parseable `simple_lang` literal syntax with current field values: `Point.{ x: 10, y: 20 }`.
  - Enums emit `Option.Some(42)` or `IoError.NotFound`.
  - Primitives, `str`, `char`, `bigint`, `bigrat`, and `bigfloat` emit valid literal tokens (`"hello\n"`, `'a'`, `12345`).
  - Dynamic collections (`Vec![T]`, `List`, `HashMap![K, V]`, `HashSet![T]`, `Deque![T]`, `BinaryHeap![T]`) implement `Repr` manually to emit **valid empty constructor code** without dumping element data (e.g., `collections.Vec![i64](cap: 1024)`). `repr` names types as a program does that imports their module. Containers of your own get that name with `type_name![T]()`. <!-- rule: fmt.repr accept-only -->
- **Printing & Format Strings**:
  - Builtins: `print(val)`, `println(val)`, `eprint(val)`, `eprintln(val)`, and `dbg(expr)` (prints `[file:line] expr = <repr>` to `stderr` and returns `expr`).
  - Format strings `f"..."`: `{x}` uses `Display` (falling back to `Repr`); `{x:r}` forces `Repr`; `{x:x}` / `{x:.2f}` / `{n:z}` are [specifiers](specification.md#2-lexical-structure-implemented-today). `f"..."` gives an owned `String`, allocated in the active `Region` or else on the heap.
  - `FmtBuf` is what `fmt` and `repr` write into, with `write_str` and `write_char`. `f"..."`, `print`, and `fmt` methods that call each other all append to one buffer, so no text is made to be copied.
- **`String`** is a struct of `std.core`, known everywhere without an import. It holds an address, a length, a capacity, and the region it belongs to, and takes no memory while it is empty. `String(text)` copies a text and `String(cap: n)` takes memory in advance. Its methods are `len`, `cap`, `is_empty`, `push_str`, `push_char`, `reserve`, and `clear`; `s[..]` or `s as str` lends its text, and `s as []u8` its bytes.

---

### 1.9 Multi-Module Resolution & `slang.lock`
Import paths resolve in three deterministic stages:
1. **`std.*`** — resolved from `--std-path` / `SLANG_STD_PATH` / toolchain `std/`.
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
| `std.core` | `Option![T]`, `Result![T, E]`, `Any`, `Union![...]`, `Drop`, `ScopeGuard`, `Eq`, `Ord`, `Hash`, `Display`, `Format`, `Repr`, `FromStr` and `ParseError` (`i64.from_str("42")` and the same for every number type), `Owned`, `Cell`, `Rc`, `Arc` |
| `std.collections` | `Vec![T]`, `List`, `HashMap![K, V]`, `HashSet![T]`, `Deque![T]`, `BinaryHeap![T]`, `ByteBuf`, `sort`, `sort_by`, `sort_by_key`, `sort_unstable`, `sort_unstable_by`, `sort_unstable_by_key`, `copy_of` |
| `std.io` | `Reader`, `Writer`, `Seeker`, `Closer`, `SeekFrom`, `IoError`, `BufReader`, `BufWriter`, `MemWriter`, `Cursor`, `write_fully`, `stdin`/`stdout`/`stderr` |
| `std.env` | `arg(i)`, `args_count()`, `get(name)`, `cwd()` |
| `std.sync` | `Atomic![T]`, `Mutex![T]`, `MutexGuard![T]`, `Semaphore`, `WaitGroup` |
| `std.fs` | `File`, `Mapping`, `OpenOptions`, `Permissions`, `Metadata`, `rename`, `remove`, `create_dir`, `remove_dir`, `set_permissions`, `read_all`, `write_all`, `append_all`, `edit_atomic` |
| `std.testing` | `temp_dir()`: a directory for one test, removed by `slangc test` |
| `std.time` | `Duration` and its units (`nanos` … `hours`), `Instant` for measuring, `Timestamp` in UTC, `Date`, `DateTime`, `Weekday`, `Zone` (`utc`, `fixed`, `local`, `load`, `posix`), `Local`, `Format`, `ParseError` |
| `std.random` | `Random`: ChaCha8, from the system (`Random()`) or a seed (`Random.seeded(42)`); `u64`, `below`, `between`, `fraction`, `chance`, `fill`, `shuffle`, `pick`, `numbers` |
| `std.process` | `cpu_time()`: processor time of the whole process |
| `std.json` | Region-backed `JsonValue` DOM (`parse`, `parse_reader`, `encode`, `encode_pretty`, `encode_writer`) + streaming `JsonReader![R]` / `JsonWriter![W]` |
| `std.net` (not yet available) | `SocketAddr`, `TcpListener`, `TcpStream`, `UdpSocket` (non-blocking `epoll`-integrated) |
| `std.crypto` (not yet available) | Pure-`simple_lang` SHA-256, HMAC-SHA256, HKDF, ChaCha20, Poly1305, ChaCha20-Poly1305, X25519, Ed25519 |
| `std.tls` (not yet available) | Pure-`simple_lang` TLS 1.3 record layer + handshake + ALPN (`h2`/`h3`) + pinned/self-signed certs |
| `std.quic` (not yet available) | Pure-`simple_lang` QUIC v1 transport over UDP (`QuicConn`, `QuicStream`, flow control, ACK/loss recovery) |
| `std.http` (not yet available) | Unified HTTP/2 (`h2` + `h2c`, HPACK) & HTTP/3 (`h3`, QPACK) `Client`, `Server`, `Request`, `Response`, `Headers`, `Status`, `Body` |

---

## 3. Core Package Signatures

### 3.1 `std.core`
```slang ignore=a summary of std/core
pub enum Option![T] { None, Some(T) } // is_some, is_none, take, unwrap_or, map, and_then, ok_or
pub enum Result![T, E] { Ok(T), Err(E) }
pub enum Ordering { Less, Equal, Greater }

pub interface Drop { fun drop(self: *mut Self); }
// `Eq`, `Ord`, `Hash` and `Copy` as bounds (`T: Ord`) are built in: the types that have
// `==`, `<=>` or a hash, or that can be copied.

pub struct Hasher { ... }                  // new, add(value.&), finish; what `op hash` gets
pub type Lent![K] = K;                     // how a lookup takes a key: `K`, `str` or `[]T`, or `*K`
pub fun lent![K](key: *K) -> Lent![K];     // for functions that work for any `K`

pub struct ScopeGuard { ... } // implements Drop
pub fun guard(f: fun() -> ()) -> ScopeGuard;

pub struct Owned![T] { ... } // new(val), x.*, replace
pub struct Cell![T] { ... }  // new(val), get, set, replace, all through *Self
pub struct RefCell![T] { ... } // new(val), borrow() -> Ref![T], borrow_mut() -> RefMut![T]
```
- `RefCell(value)` lends its value through a `*RefCell`: any number of `Ref` guards or one `RefMut` guard at a time, checked while running (`RT0013` on a conflict).
- `Cell(value)` can be changed through any number of `*Cell` at once: it never lends what it holds, and `get` copies it out. It belongs to one coroutine.
- Fields of type `RawPtr` hold memory the struct manages itself, in `@[unsafe]` methods. They are not references; what the struct holds is described by its type arguments.
- `Owned(value)` moves a value behind a pointer that owns it: one owner, moved in O(1), destroyed with its owner. Recursive types hold their children this way (`left: Option![Owned![Node]]`). Made directly in a region block it lives in that region, and it is copied out when it leaves the block; elsewhere it uses the heap.
- `Owned(value) as Owned![Shape]`, for an interface `Shape`, owns a value of any type that fits, so a `Vec![Owned![Shape]]` can mix types. Only the methods of `Shape` can be called, and the value holds no references. A type parameter with the bound `Shape` costs nothing at run time; prefer it unless types are mixed.
- `Owned`, `Ref`, `RefMut`, `Rc`, `Arc` and `MutexGuard` lead to their value with `x.*`, `x.field`, `x.method()` and `x[i]`. `Owned`, `Rc` and `Arc` compare and hash like the value. Through `Ref`, `Rc` and `Arc` it can only be read.
- `Any` carries a compiler-generated `*TypeDesc` tag + payload pointer/inline word, unpacked via `match val { x: i64 => ..., s: str => ..., _ => ... }`.
- `Union![A, B, ...]` is a zero-boxing closed tagged union also unpacked via typed `match`.

### 3.2 `std.collections`
All containers have `len()`, `is_empty()`, and room for `cap` elements from the start with `Vec![T](cap: n)`, and allocate from the active region, nothing before the first element. `Vec`, `Deque`, `BinaryHeap`, `HashMap` and `HashSet` have `from(list)`, which takes over the elements of an array; for a `HashMap` these are pairs, and the last one with a key stays. `for x <- v` lends the elements; except for `BinaryHeap`, `for x <- move v` hands them out. They own their elements: adding takes ownership, `pop`/`remove` hand it back, `get`/`peek` lend a pointer that is valid until the container changes, and the rest is destroyed with the container:
- **`Vec![T]`**: `push(val: T)`, `pop() -> Option![T]`, `get(i: usize) -> Option![*T]`, `get_mut(i: usize) -> Option![*mut T]`, `get_or(i: usize, fallback: T) -> T` for a `T` that can be copied, `v[i]`, `v[a..b]` and `swap(i, j)` (a missing element stops the program, `RT0010` and `RT0011`), `truncate(n)`, `split_off(at)` (the elements from `at` on, in a new list of exactly their number; past the end stops the program, `RT0010`), `len() -> usize`, `is_empty() -> bool`, `cap() -> usize`, `clear()`; `v[..]` lends the elements as a `[]T`, or a `[]mut T` where one is needed.
- **`List`** (heterogeneous `Vec![Any]`): `push![T](val: T)`, `get(i: usize) -> Option![Any]`, `len() -> usize`.
- **`HashMap![K: Eq + Hash, V]`**: `insert(k: K, v: V) -> Option![V]`, `get(k: Lent![K]) -> Option![*V]`, `get_mut(k: Lent![K]) -> Option![*mut V]`, `get_or(k: Lent![K], fallback: V) -> V`, `map[k]` (a missing key stops the program, `RT0019`; `map[k] = v` only replaces), `remove(k: Lent![K]) -> Option![V]`, `contains(k: Lent![K]) -> bool`, `for key, value <- map` (in an order that differs from run to run), `len() -> usize`.
- **`HashSet![T: Eq + Hash]`**: `insert(v: T) -> bool`, `contains(v: Lent![T]) -> bool`, `remove(v: Lent![T]) -> bool`, `len() -> usize`.
- **`Deque![T]`**: `push_back(v: T)`, `push_front(v: T)`, `pop_front() -> Option![T]`, `pop_back() -> Option![T]`, `get`, `get_mut`, `get_or` and `d[i]` as for `Vec`, counted from the front, `len() -> usize`.
- **`BinaryHeap![T: Ord]`**: `push(v: T)`, `pop() -> Option![T]`, `peek() -> Option![*T]`, `len() -> usize`.
- **`ByteBuf`** (any bytes; text is built with the built-in `String`): `push_byte`, `push_bytes`, `push_str`, `b as []u8` for the bytes, `as_str() -> str` (stops the program when the bytes are not UTF-8), `as_bytes_mut() -> []mut u8`, `resize(len)` (cuts, or fills up with zeros), `clear()`.
- **Sorting**: `sort![T: Ord](items: []mut T)` uses `<`, `sort_by(items, cmp)` a function that returns an `Ordering`, `sort_by_key(items, key)` the `Ord` key that a function gives for each element: `sort(v[..])` for a `Vec` or an array, `sort(v[2..5])` for a part. These keep equal elements in their order and take n/2 elements of extra memory (natural runs merged in powersort order). `sort_unstable`, `sort_unstable_by` and `sort_unstable_by_key` may reorder equal elements and take no extra memory (pattern-defeating quicksort, heapsort when partitions stay uneven); they are usually faster for numbers. Sorting is always in place; `copy_of(v[..])` makes a `Vec` of copies first (`T: Copy`) to keep the original. Floats have no `<=>`; `core.compare_floats` puts every NaN last.

### 3.3 `std.io` & `std.env`
```slang
pub enum SeekFrom { Start(u64), Current(i64), End(i64) }
pub enum IoError { NotFound, PermissionDenied, AlreadyExists, WouldBlock, BrokenPipe, UnexpectedEof, InvalidInput, OsError(i32) }

pub interface Reader { fun read(self: *mut Self, buf: []mut u8) -> Result![usize, IoError]; }
pub interface Writer {
    fun write(self: *mut Self, buf: []u8) -> Result![usize, IoError];
    fun flush(self: *mut Self) -> Result![(), IoError];
}
pub interface Seeker { fun seek(self: *mut Self, pos: SeekFrom) -> Result![u64, IoError]; }
pub interface Closer { fun close(self: *mut Self) -> Result![(), IoError]; }
```
- `BufReader![R: Reader]` (`read_line(out: *mut String)`, which fails with `InvalidInput` on bytes that are not UTF-8, `read_exact(...)`, `peek_byte()`, `read_byte()`, `fill()`, and `consume(n)` with the `@[unsafe]` `buffered()`, which shows the bytes read ahead so that a parser can take a run of them at once), `BufWriter![W: Writer]` (`write_all(...)`, `write_str(...)`, `flush()`), each taking the inner reader or writer by value or as `*mut R`; `MemWriter` (in-memory `Writer`), `Cursor` (in-memory `Reader`/`Seeker`), `write_fully(w, data)`.
- `read` fills `buf` from its start and returns how many bytes it read; `Ok(0)` means the end of the input. `write` may write fewer bytes than it was given; `write_fully` repeats it. Reading or writing more than `buf` holds cannot be claimed: `BufReader` and `BufWriter` fail with `InvalidInput`.
- `stdin()`, `stdout()`, `stderr()`.
- `std.env`: `args_count() -> usize`, `arg(i: usize) -> Option![str]`, `get(name: str) -> Option![String]` (`None` when unset or not UTF-8), `cwd() -> Result![String, IoError]`.

### 3.4 `std.sync`
Coroutine-aware primitives (park/wake tasks in the M:N scheduler instead of blocking OS worker threads):
Every operation takes `*Self`, so tasks share these as `*T` (memory rule 8).
- `Atomic![T: Word]`: `Atomic![i64]()` is 0, `Atomic(initial: 5)` is 5; `load()`, `store(v)`, `swap(v) -> T`, `compare_exchange(expected, desired) -> bool`, and for integers `fetch_add(d) -> T`, `fetch_sub(d) -> T`.
- `Mutex![T]`: `lock() -> MutexGuard![T]` (`guard.*` is the value, and dropping the guard unlocks); the guard is the only way to the value while it lives.
- `Semaphore`: `new(permits: i64)`, `acquire()`, `release()`.
- `WaitGroup`: `add(delta: i64)`, `done()`, `wait_all()`.

### 3.5 `std.fs`
- `File` (implements `Reader`, `Writer`, `Seeker`, `Closer`, `Drop`):
  - `File.open(path: str)`, `File.create(path: str)`, `File.open_append(path: str)`, `File.open_rw(path: str)`, `File.open_with(path: str, opts: OpenOptions)`.
  - `read`, `write`, `pread(offset: u64, buf: []mut u8)`, `pwrite(offset: u64, buf: []u8)`, `seek`, `truncate(len: u64)`, `sync()`, `set_permissions(perms: Permissions)`, `metadata() -> Result![Metadata, IoError]`, `close()`.
- `Permissions(mode: u32)`, `Metadata` (`size: u64`, `mode: u32`, `mtime_ns: i64`, `is_file: bool`, `is_dir: bool`).
- `Mapping`: `Mapping.open(path: str) -> Result![Mapping, IoError]` maps a whole file read only, `bytes() -> []u8` gives its bytes for as long as it lives, `len()`; unmapped when it is destroyed. `open` is `@[unsafe(call)]`: another program may change the file underneath it, and shortening the file stops the program when the lost part is read.
- Free helpers: `rename(old: str, new: str)`, `remove(path: str)`, `remove_dir(path: str)`, `create_dir(path: str)`, `set_permissions(path: str, perms: Permissions)`, `read_all(path: str) -> Result![ByteBuf, IoError]`, `read_text(path: str) -> Result![String, IoError]`, `write_all(path: str, data: []u8)`, `append_all(path: str, data: []u8)`, `edit_atomic(path: str, editor: fun([]u8) -> Result![Vec![u8], IoError])`.

### 3.6 `std.json`
- Anything can be written as JSON when it is a number of at most 64 bits, `bigint`, `bool`, `str`, `()`, `JsonValue`, `Option![T]`, `Vec![T]`, `HashMap![str, V]`, `HashMap![String, V]`, `String`, slice, array, tuple, `Union![...]`, or a (named or anonymous) struct of these. The compiler derives this per type. A type with its own `fun to_json![W: io.Writer](self: *Self, w: *mut JsonWriter![W]) -> Result![(), IoError]` uses that instead; other types, such as `Result`, are rejected (`S0031`). An enum of your own is written as an object with its variant and what it holds: `{"type":"Circle","value":2.5}`; `value` is left out for a variant that holds nothing and is an array for several values. <!-- rule: json.derive -->
- `JsonValue` enum (`Null`, `Bool(bool)`, `Int(i64)`, `BigInt(bigint)`, `Float(f64)`, `Str(String)`, `Array(Vec![JsonValue])`, `Object(JsonObject)`) owns everything it holds; parsed inside a region block, it lives in that region. A parsed array or object takes exactly the memory of its elements. A `JsonObject` keeps its `JsonMember`s (`key`, `value`) sorted by key, so `get(key)` searches by halves and writing gives the same text for the same members; the last of duplicate keys wins, and the order of the document is not kept. Accessors (`as_i64`, `as_str`, `as_object`, `get`, `at`, ...) return an `Option`.
- DOM API: `parse(src: str)`, `parse_reader![R: Reader](r: *mut R)`, `encode![T](val: T) -> Result![String, JsonError]`, `encode_pretty![T](val: T)`, `encode_writer![W: Writer, T](w: *mut W, val: T, indent: usize = 0)`. Pass `x.&` to keep `x`. NaN and infinity have no JSON form and fail too.
- Per-request pool: a server keeps one `Region` per connection and activates it for each request, so parsing reuses the same memory instead of calling `malloc`:
  ```slang
  import std.json;

  struct Conn { pool: Region; }
  fun serve(c: *mut Conn, body: str) -> i64 {
      return region r(from: c.pool.&mut) {
          const doc = json.parse@(region: r)(body).unwrap_or(json.JsonValue.Null);
          yield doc.get("id").unwrap_or(doc.&).as_i64().unwrap_or(-1);
      };   // doc is destroyed; the memory stays in c.pool for the next request
  }
  ```
  `std.net` and `std.http` will take the pool the same way.
- Streaming API: `JsonReader![R: Reader]` (`next_token() -> Result![JsonToken, JsonError]`; nesting is limited to `max_depth`, 512 by default, and a token's text points into the reader, so it is used up before the next call: the compiler rejects keeping it across one) and `JsonWriter![W: Writer]` (`write![T](val: T)`, `field![T](k: str, val: T)`, `begin_object()`, `key(k: str)`, `end_object()`, `begin_array()`, `end_array()`, `write_str()`, `write_i64()`, `write_u64()`, `write_f64()`, `write_bigint()`, `write_bool()`, `write_null()`, `flush()`). Calls that would produce invalid JSON fail with `InvalidInput`. The writer does not buffer: wrap files and sockets in `io.BufWriter`.

### 3.7 `std.time`, `std.random`, `std.process`

```slang
import std.random;
import std.time;

fun main() {
    const start = time.Instant.now();
    var dice = random.Random.seeded(7);
    var total = 0;
    for n <- dice.numbers(low: 1, high: 6, count: 1000) {
        total += n;
    }
    assert(total >= 1000 and total <= 6000);
    assert(start.elapsed() >= time.nanos(0));
    const t = time.Timestamp.from_unix(1797675300);
    println(t.text(format: time.Format.Http));
    println(f"{time.minutes(90)}");
}
```

- `Instant` and `Timestamp` cannot be mixed, so a clock that someone sets never spoils a measurement.
- A day is not always 24 hours, so there is no `days` duration: `date.add_days(1)` counts days of the calendar, `t.add(d)` lengths of time. One month after 31 January is the last day of February.
- `zone.resolve(dt)` gives `Local.One`, `Local.Two` (the hour that happens twice when clocks go back) or `Local.Never` (the hour that is skipped), so `match` asks for all three.
- `Timestamp` reaches from 1677 to 2262; `Date` from 9999 years before 1 AD to 9999. Leap seconds are not counted.
- The same seed gives the same numbers on every machine and in every later version. Keys and tokens come from the system's random bytes, not from `Random`.

### 3.8 `std.net`, `std.crypto`, `std.tls`, `std.quic`, `std.http`
None of these packages exists yet; this is their planned shape.
- `std.net`: `SocketAddr.parse("127.0.0.1:8443")`, `TcpListener.bind(addr)`, `TcpStream.connect(addr)`, `UdpSocket.bind(addr)`.
- `std.tls`: `TlsConfig` (self-signed/pinned Ed25519 cert + ALPN `["h2"]`), `TlsStream.connect(tcp, cfg)`, `TlsListener.accept(tcp, cfg)`.
- `std.quic`: `QuicConfig` (ALPN `["h3"]`), `QuicEndpoint.bind(addr, cfg)`, `QuicConn`, `QuicStream` (`Reader`/`Writer`/`Closer`).
- `std.http`:
  - `Context![S]` (`state: *S`, `deadline_ns: i64`, `done: Chan![bool]`, `is_cancelled() -> bool`) and `Handler` interface (`fun serve(self: *Self, req: *Request) -> Response`).
  - `Version` (`Http2`, `Http3`), `Status`, `Headers`, `Body`, `Request`, `Response`.
  - `Server.listen_h2![S](addr, tls_cfg, state: move S, handler: fun(*Context![S], *Request) -> Response, stop: Chan![bool])`, `Server.listen_h2c![S](...)`, `Server.listen_h3![S](...)`.
  - `Client.new(tls_cfg)` -> `get(url)`, `post(url, headers, body)`, `request(req, version: Version)`.
