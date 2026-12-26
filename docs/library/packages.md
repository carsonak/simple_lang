# Standard Library: Core Package Signatures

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
- `Owned`, `Ref`, `RefMut`, `Rc`, and `Arc` and `MutexGuard` of `std.sync`, lead to their value with `x.*`, `x.field`, `x.method()` and `x[i]`. `Owned`, `Rc` and `Arc` compare and hash like the value. Through `Ref`, `Rc` and `Arc` it can only be read.
- `Any` carries a compiler-generated `*TypeDesc` tag + payload pointer/inline word, unpacked via `match val { x: i64 => ..., s: str => ..., _ => ... }`.
- `Union![A, B, ...]` is a zero-boxing closed tagged union also unpacked via typed `match`.

### 3.2 `std.collections`

All containers have `len()`, `is_empty()`, and room for `cap` elements from the start with `Vec![T](cap: n)`, and allocate from the active region, nothing before the first element. `Vec`, `Deque`, `BinaryHeap`, `HashMap` and `HashSet` have `from(list)`, which takes over the elements of an array; for a `HashMap` these are pairs, and the last one with a key stays. `for x <- v` lends the elements; except for `BinaryHeap`, `for x <- move v` hands them out. They own their elements: adding takes ownership, `pop`/`remove` hand it back, `get`/`peek` lend a pointer that is valid until the container changes, and the rest is destroyed with the container. Printing a container shows its elements, `[1, 2]` or `{"a": 1}`, and `{v:r}` the code that makes it:

- **`Vec![T]`**: `push(val: T)`, `pop() -> Option![T]`, `extend(...slices: []T)` and `concat(...slices: []T) -> Vec![T]` (`T: core.Dup`), `append(other: Vec![T])` (consumes `other` for any `T`), `get(i: usize) -> Option![*T]`, `get_mut(i: usize) -> Option![*mut T]`, `get_or(i: usize, fallback: T) -> T` for a `T` that can be copied, `v[i]`, `v[a..b]` and `swap(i, j)` (a missing element stops the program, `RT0010` and `RT0011`), `truncate(n)`, `split_off(at)` (the elements from `at` on, in a new list of exactly their number; past the end stops the program, `RT0010`), `len() -> usize`, `is_empty() -> bool`, `cap() -> usize`, `reserve(extra)` (room for so many more elements), `clear()`; `v[..]` lends the elements as a `[]T`, or a `[]mut T` where one is needed.
- **`List`** (heterogeneous `Vec![Any]`): `from(list)`, `push(val: Any)`, `get(i: usize) -> Option![Any]`, `len() -> usize`.
- **`HashMap![K: Eq + Hash, V]`**: `insert(k: K, v: V) -> Option![V]`, `get(k: Lent![K]) -> Option![*V]`, `get_mut(k: Lent![K]) -> Option![*mut V]`, `get_or(k: Lent![K], fallback: V) -> V`, `map[k]` (a missing key stops the program, `RT0019`; `map[k] = v` only replaces), `remove(k: Lent![K]) -> Option![V]`, `contains(k: Lent![K]) -> bool`, `for key, value <- map` (in an order that differs from run to run), `len() -> usize`.
- **`HashSet![T: Eq + Hash]`**: `insert(v: T) -> bool`, `contains(v: Lent![T]) -> bool`, `remove(v: Lent![T]) -> bool`, `len() -> usize`.
- **`Deque![T]`**: `push_back(v: T)`, `push_front(v: T)`, `pop_front() -> Option![T]`, `pop_back() -> Option![T]`, `reserve(extra)`, `extend(...slices: []T)` and `concat(...slices: []T) -> Deque![T]` (`T: core.Dup`), `append(other: Deque![T])` (consumes `other` for any `T`), `get`, `get_mut`, `get_or` and `d[i]` as for `Vec`, counted from the front, `len() -> usize`.
- **`BinaryHeap![T: Ord]`**: `push(v: T)`, `pop() -> Option![T]`, `peek() -> Option![*T]`, `len() -> usize`.
- **`ByteBuf`** (any bytes; text is built with the built-in `String`): `from(bytes)`, `push_byte`, `extend(...parts: []u8)`, `concat(...parts: []u8) -> ByteBuf`, `append(other: ByteBuf)`, `b as []u8` for the bytes, `as_str() -> str` (stops the program when the bytes are not UTF-8), `as_bytes_mut() -> []mut u8`, `resize(len)` (cuts, or fills up with zeros), `reserve(extra)`, `clear()`.
- **Sorting**: `sort![T: Ord](items: []mut T)` uses `<`, `sort_by(items, cmp)` a function that returns an `Ordering`, `sort_by_key(items, key)` the `Ord` key that a function gives for each element: `sort(v[..])` for a `Vec` or an array, `sort(v[2..5])` for a part. These keep equal elements in their order and take n/2 elements of extra memory (natural runs merged in powersort order). `sort_unstable`, `sort_unstable_by` and `sort_unstable_by_key` may reorder equal elements and take no extra memory (pattern-defeating quicksort, heapsort when partitions stay uneven); they are usually faster for numbers. Sorting is always in place; `copy_of(v[..])` makes a `Vec` of copies first (`T: core.Dup`) to keep the original. Floats have no `<=>`; `core.compare_floats` puts every NaN last.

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
- `stdin()`, `stdout()`, `stderr()`, the last two with `write_str(text)`, which writes all of it. A coroutine that waits for input lets others run and can be cancelled. When a program is started without one of the three, it gets `/dev/null` there.
- `pipe()` gives a `PipeReader` and a `PipeWriter`: what is written to one is read from the other. A coroutine that waits at a pipe lets others run. Reading gives `Ok(0)` once every writer is dropped; writing fails with `BrokenPipe` once the reader is.
- `std.env`: `args_count() -> usize`, `arg(i: usize) -> Option![str]`, `get(name: str) -> Option![String]` (`None` when unset or not UTF-8), `cwd() -> Result![String, IoError]`.

### 3.4 `std.sync`

A coroutine that waits for one of these gives its thread to others. `Mutex`, `Semaphore`, and `RwLock` writers let a running coroutine go before waiting ones for up to about a millisecond, because that saves many switches between coroutines; after a millisecond of waiting, the longest-waiting coroutine is served directly. On `RwLock`, a waiting writer still blocks new readers so writers cannot starve.
Every operation takes `*Self`, so tasks share these as `*T`.

- `Atomic![T: Word]`: `Atomic![i64]()` is 0, `Atomic(initial: 5)` is 5; `load()`, `store(v)`, `swap(v) -> T`, `compare_exchange(expected, desired) -> bool`, and for integers `fetch_add(d) -> T`, `fetch_sub(d) -> T`.
- `Arc![T]`: a value with several owners in any coroutines. `dup()` makes another owner, and the last one destroys the value; `strong_count() -> i64`. Like `Rc` in `std.core`, it only lends its value for reading, so what several coroutines change goes into an `Arc![Mutex![T]]`.
- `Mutex![T]`: `lock() -> MutexGuard![T]` (`guard.*` is the value, and dropping the guard unlocks); the guard is the only way to the value while it lives.
  `try_lock() -> Option![MutexGuard![T]]` does not wait. Locking a mutex twice in one coroutine stops the program (`RT0023`).
- `RwLock![T]`: `read() -> ReadGuard![T]` for several readers at the same time, `write() -> WriteGuard![T]` for one writer alone. A coroutine that reads must not lock again before its guard is gone.
- `Semaphore`: `new(permits: i64)`, `acquire()`, `try_acquire() -> bool`, `release()`.
- `WaitGroup`: `add(delta: i64)`, `done()`, `wait()`, which waits until the count is 0. Below 0 the program stops (`RT0024`).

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
- Per-request pool: a server that answers the requests of a connection one after the other keeps one `Region` per connection and activates it for each request, so parsing reuses the same memory instead of calling `malloc`:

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

  A server that answers several requests of one connection at the same time needs a region for each of them; section 3.8 says how `std.http` will do that.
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

- `time.sleep(d)` lets other coroutines run for at least `d`. Any number of coroutines can sleep at the same time; they need no threads. Cancelling ends a sleep.
- `Instant` and `Timestamp` cannot be mixed, so a clock that someone sets never spoils a measurement.
- A day is not always 24 hours, so there is no `days` duration: `date.add_days(1)` counts days of the calendar, `t.add(d)` lengths of time. One month after 31 January is the last day of February.
- `zone.resolve(dt)` gives `Local.One`, `Local.Two` (the hour that happens twice when clocks go back) or `Local.Never` (the hour that is skipped), so `match` asks for all three.
- `Timestamp` and `Date` reach from the year -9999 to 9999, a `Duration` 292 years in both directions. What would lie outside becomes the first or last value, so a date that is far away never turns into one in the past. Leap seconds are not counted.
- `unix_nanos()` is an `i128`: an `i64` would only reach from 1677 to 2262.
- `process.run(args)` runs another program to its end and gives what it has printed. An exit status other than 0 is an error, so `?` hides no failure:

  ```slang
  import std.process;
  import std.time;

  fun main() -> Result![(), process.ProcessError] {
      const out = process.run(["sort", "-r", "/etc/hostname"], timeout: time.seconds(10))?;
      print(out.stdout_text()?);
      return Result.Ok(());
  }
  ```

  `ProcessError` tells why it did not work: `NotFound` (no such program, or a script whose interpreter is missing), `Failed(Output)`, `TimedOut(Output)` or `Io(IoError)`. An `Output` has the `status`, and `stdout` and `stderr` as a `ByteBuf` each.
- No shell reads the arguments, so spaces, quotes and `;` in them mean nothing. For a pipeline, start `["sh", "-c", script]`, and never put text from outside into the script.
- `process.start(args)` runs a program beside this one and gives a `Child` with `wait()`, `stop()`, which asks it to end, `kill()` and `id()`. With `stdin: process.Stream.Pipe` and the like, `child.stdin`, `child.stdout` and `child.stderr` are pipes to it. Waiting for a program or a pipe lets other coroutines run.
- A program ends with its `Child`: dropping it kills the program, unless it has ended. `(move child).detach()` lets it run on. What the program itself has started is not killed.
- A started program gets its three standard streams and no other open file.
- `process.stop_requests()` gives a channel that receives `StopRequest.Interrupt` for Ctrl-C and `StopRequest.Terminate` when the system asks the program to end; neither ends it any more. `process.exit(status)` ends the program at once, without destructors.
- `process.set_exit_wait(limit: time.seconds(30))` gives detached coroutines more time for their destructors after `main` has returned, than the 5 seconds that are usual.
- The same seed gives the same numbers on every machine and in every later version. Keys and tokens come from the system's random bytes, not from `Random`.

### 3.8 `std.net`, `std.crypto`, `std.tls`, `std.quic`, `std.http`

`std.crypto` exists: hashes (`Sha256`, `Sha384`, `Sha512`), HMAC with each of them, HKDF with SHA-256 and SHA-384, `Aes128Gcm`, `ChaCha20Poly1305`, `x25519`, `ed25519_sign`, `ed25519_verify` and `random_bytes`. Secrets are compared with `ct_eq` and wiped with `ct_zero`.

The other packages do not exist yet. This is their planned shape, and names may still change:

- `std.net`: `SocketAddr.from_str("127.0.0.1:8443")`, `TcpListener.bind(addr)`, `TcpStream.connect(addr)`, `UdpSocket.bind(addr)`.
- `std.tls`: `TlsClientConfig` (whom to trust) and `TlsServerConfig` (certificate and key), `TlsStream.connect(tcp, config, name)`, `TlsStream.accept(tcp, config)`, `TlsListener`.
- `std.quic`: `QuicEndpoint.bind(addr, config)`, `QuicConn`, `QuicStream` (`Reader`, `Writer`, `Closer`).
- `std.http`: `Client` and `Server` with the same `Request`, `Response`, `Headers` and `Body` for every version of HTTP. A server calls the `serve(self: *Self, ctx: *mut Context, req: *Request) -> Response` of a `Handler`; what all requests share is in the handler's own fields, and `Context` holds the deadline, the cancellation and the values of one request.

**Why each request has a region of its own.** What a request allocates should cost little and be gone when the response is written, which is what a region does. HTTP/2 and HTTP/3 answer many requests of one connection at the same time, each in a coroutine of its own, so one region per connection is not enough:

- A region belongs to one coroutine, and lending it to another is refused (`S0043`). A lock would allow it, and every allocation in every program would pay for that lock.
- Requests end in any order. The first one to end would empty the region while the others still read from it.

So a connection keeps a list of idle regions. A request takes one, or a new one when the list is empty; the region is moved into the coroutine of the request, and moved back when the response is written. It has one owner at any time, needs no lock, and keeps its memory for the next request, so a connection does not ask the system for memory again and again. A handler sees nothing of this: it runs in the region of its request.
