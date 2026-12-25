# `simple_lang` Memory Model & Coroutines Architecture

`simple_lang` achieves deterministic, GC-free safety and Go-like concurrency through **isolated-by-default value semantics**, **generational arena `Region`s**, **`Drop`-driven deterministic cleanup**, and **dual-entry stackless LLVM coroutines**.

---

## 1. Isolated-by-Default Ownership & Cache-Local Block Arenas

Values in `simple_lang` are **isolated by default** (there is no `isolated` keyword): structs and primitives move by value (`move` transfers ownership and invalidates the source binding statically), preventing shared-mutable data races without programmer annotations. Returning or yielding a local moves it implicitly; other by-value uses of an owning local need `move`, and numbers (`bigint`, `bigrat`, `bigfloat`) and shared handles (`Chan![T]`, function values, `Any`) are duplicated instead. The full rules are in `specification.md` §5, "Ownership & `move`".

Destructors run through per-scope cleanups: every exit from a block (fallthrough, `return`, `?`, `break`, `continue`, `yield`) destroys the values still owned there, newest first, after running the `finally` blocks of the loops it leaves. A local moved on only some paths carries a runtime ownership flag, so it is destroyed exactly once.

For cyclic structures, variable-length ASTs/graphs, and batch temporary allocations with strong L1/L2 spatial locality, `simple_lang` provides **`Region` arenas**:

### Block Arenas & Reusable Pools

```slang run
import std.collections;
import std.json;

struct Conn { pool: Region; }

fun squares(n: i64) -> collections.Vec![i64] {
    var v = collections.Vec![i64](); // in the region that the caller passed
    for i <- 0..n { v.push(i * i); }
    return move v;
}

fun id_of(c: *mut Conn, body: str) -> i64 {
    return region r(from: c.pool.&mut) {
        const doc = json.parse@(region: r)(body).unwrap_or(json.JsonValue.Null);
        yield doc.get("id").unwrap_or(doc.&).as_i64().unwrap_or(-1);
    }; // `doc` is destroyed; the memory stays in `c.pool` for the next request
}

fun main() {
    const text = :sum region work(cap: 65_536) {
        const all = squares@(region: work)(10); // lent explicitly
        yield :sum f"{all.len()} squares";      // copied out of `work`
    }; // `work` and everything in it are gone
    println(text);
    var c = Conn.{ pool: Region() };
    println(f"{id_of(c.&mut, "{\"id\":7}")} {id_of(c.&mut, "{}")}");
}
```

```text output
10 squares
7 -1
```

- Opening `region { ... }` or `region r(cap: N) { ... }` makes a fresh region, active for that lexical scope, and frees it at the end.
- **Stored regions**: `Region()` and `Region(cap: n)` give a `Region` that holds memory but no objects. It is an ordinary owned value: it can be stored in a struct, returned, or sent, and is freed with its owner. `region r(from: pool.&mut) { ... }` activates it for one block; when the block ends, its objects are destroyed and the memory is kept for the next block, so repeated work (one request, one parse) takes no new memory after the first time.
- **The active region stays in its block**: inside the block, `r` is a `*mut Region`. It can be lent to calls with `f@(region: r)(...)` or passed as `*Region`, but returning, yielding, moving, or capturing it with `move` is an error (`S0039`). A stored `Region` cannot take allocations before it is activated (`S0039`).
- **Reuse inside a region**: a region keeps blocks of up to 2048 bytes that are freed (when a `Vec`, `HashMap`, `Deque`, or `String` grows) on free lists by size class, and its next allocations of that size take them first. Larger blocks are kept until the region ends or is reset.
- **What uses a region**: `Type(...)`, `f"..."`, and closures written directly in a region block use that region. So does every function of a type that has no `self` and returns `Self`, such as `Vec.from(...)`. Inside a function, they use the region the caller passed, or else the heap.
- **Calls pass nothing by default**: a call hands over a region only when it says `f@(region: r)(...)`. A function hands on its own with `f@(region: active_region())(...)`.
- **Leaving a region**: a `String`, `Vec`, `Deque`, `HashMap`, or a struct, enum, or tuple holding one is copied out of the region when `yield`, `return`, or `?` takes it out of the block, and when it is assigned to a variable declared outside the block. The copy goes to the region the destination lives in; a place reached through a pointer or slice gets the heap. Values already in the destination's memory are not copied, so such a move stays $O(1)$. References (`str`, `*T`, slices) are never copied: they do not own what they point to.
- **Leaving through a call**: a value handed to a function that keeps it elsewhere, as in `outer.push(move s)`, is copied out of the region too. A closure or `Any` that holds memory of a region cannot be copied like that, so it cannot leave the block (`S0041`).
- **Leaving for another task**: arguments of `cor`, values sent over a channel, and the contents of an `Rc`, `Arc`, `Cell`, `Mutex` or `RwLock` are copied out of every region, also of one that a caller opened. A program that never makes a region skips the search for such memory.
- **Containers**: `Vec`, `List`, `Deque`, `BinaryHeap`, `HashMap`, and `HashSet` remember the region that was active when they were created and keep allocating from it; created outside any region, they use the heap. Their elements are still destroyed normally. Such a container must not outlive its region: using it afterwards traps (`RT0002`). Std code reaches the region through the `active_region()` builtin, usually wrapped in `core.Arena`.
- **Boundaries**: a region belongs to the coroutine that opened it, because two that allocate there at the same time would damage it. A task starts without a region and cannot be lent one: not with `cor f@(region: r)(...)`, and not as a `*mut Region` (`S0043`). It can open a `region` block of its own; what it returns is copied out. What a task is lent as `*mut` or `[]mut` and could make larger, such as a `Vec`, is moved to the heap when the task starts, and stays there. That is not possible for what a closure in a variable captured, so such a closure cannot start a task (`S0043`); one that is written at the `cor` can. Calls through function values follow the same rule as other calls.
- **Call-Site Region (`@`)**: To have a helper place what it returns in a chosen arena, callers write `foo@(region: target_r)(args)`.

---

## 2. Slab Allocation, Superblocks & `MADV_DONTNEED` Safety

Under the hood, a `Region` is backed by geometrically scaled power-of-two slab classes (`256 B .. 256 KB`) carved from OS superblocks:

1. **Worker-Thread LIFO Slab Pools**: Coroutine scheduler workers maintain thread-local LIFO free lists per size class, turning almost all region allocations and frees into cache-hot pointer pops without touching global locks.
2. **Free Lists by Size Class**: blocks of 16 to 2048 bytes freed inside a region are reused by its next allocations of the same class; nothing is returned to the system until the region ends.
3. **Bulk Reclamation and Reset**: Dropping a `Region` returns all its slabs to the worker pool. Resetting one (the end of a `region r(from: pool)` block) keeps its slabs for the next use and changes its generation, so containers left from before trap. Large multi-page slabs give their pages back lazily via `madvise(MADV_DONTNEED)` while pooled, and the OS zero-fills them on reuse.

---

## 3. Generational Fat Pointers & Static Dominance Elision

Non-owning references allocated inside a `Region` use **fat pointers** pairing a raw payload pointer with a 64-bit descriptor metadata word:

- **Descriptor Layout**: Bits `[63:8]` hold a **56-bit generation counter** (`0` is permanently reserved as the tombstone generation); bits `[7:0]` hold flags, of which one is used: the region is gone.
- **Type-Stable Descriptor Slabs**: Region Header / Descriptor metadata live in type-stable pages separate from mutable payloads so stale pointers always read valid descriptor memory without wild segfaults.
- **2-Instruction Runtime Fallback & LLVM Elision**:
  - At use time, checking a region pointer requires comparing the pointer's stored generation against the `RegionHeader` generation (two non-atomic instructions on single-coroutine arenas).
  - The compiler's **static lifetime and dominance verification pass** proves when a `Region` dominates a dereference, and leaves out the runtime check there.

---

## 4. Nested & Overlapping Lifetimes (Without Heap Tracing or Cycle Leaks)

| Lifetime Pattern | Construct | Mechanism & Complexity |
| --- | --- | --- |
| **Scoped / Nested** | `{ ... }`, `region { ... }`, `for ... finally { ... }` | Deterministic reverse-lexical `Drop` hook (`fun drop(self: *mut Self)`) on every block exit (acts like Python `with`; no `defer` keyword). Zero heap tracking. |
| **Ad-hoc Cleanup / FFI** | `ScopeGuard` (`guard(...)`) | Stdlib RAII handle running an explicit rollback closure on scope exit. |
| **Trees** | owned fields, `Vec![T]`, `Option![Owned![T]]` | One owner per value, so no cycles and nothing to count or trace. |
| **Cyclic Graphs** | a `region` block and `*T` links (`r.alloc(value) -> *T`, `Cell`, `RefCell`) | Nodes point at each other freely; the whole graph is freed when the region ends. No reference counts and no cycle detection. |
| **Small Shared Objects** | `Rc![T]`, `Arc![T]`, `Arc![Mutex![T]]` | Reference counts only where written, with no cycle collector: a cycle of `Rc` leaks, so cyclic data belongs in a region. |

---

## 5. Coroutines

A function does not say whether it may wait. Every function is declared with `fun`, and the call decides how it runs:

- `foo(x)` runs it now, and the caller goes on when it has returned.
- `const t = cor foo(x);` starts it as a task of its own and gives a `Task![T]`:
  - `wait t` waits for the result and gives it.
  - `t.cancel()` asks the task to end and waits until its destructors have run. A task handle that is destroyed does the same.
  - `t.detach()`, or `cor foo(x);` as a statement, lets the task run without a handle.
  - `t.is_done()` tells whether `wait t` would return at once.
  - `t.wait_timeout(d)` waits for at most the `time.Duration` `d`. It gives a `Result![T, Task![T]]`: `Ok` with the result, or `Err` with the task, which goes on and can be waited for again, cancelled or detached.
- `Task.all(tasks)` and `Task.race(tasks)` wait for a `Vec` of tasks: `all` gives every result, in the order of the tasks, and `race` the one that comes first, after cancelling the others.
- `yield;` lets every other ready coroutine go first.

A coroutine that waits, for a task, a channel or a lock of `std.sync`, gives its thread to others. A cancelled task notices it at its next wait or in a loop, runs its destructors, and ends. It does not notice it in the loop of a function that it calls and that never waits: that function runs to its end first. Destructors themselves are never cut short.

### How they run

- **Workers**: by default one thread for each processor core that the program may use. They start when there is work for them, so a program without coroutines starts none. When `main` waits for something, its thread is one of them.
- **Sharing time**: a coroutine that runs for long is asked to yield after 10 to 20 ms. Code that cannot yield, such as a C function, keeps its thread, and the scheduler starts another one in its place.
- **Blocking calls** in `std` that may take long, such as reading a file or waiting for a program, announce themselves, so another thread takes over at once.
- **Memory**: a waiting coroutine keeps only a frame with the variables that it needs afterwards, not a stack.

How this works inside, and what a change must keep, is in [The Concurrency Runtime](compiler/concurrency_runtime.md).

### Settings

A running program reads these from its environment:

| Variable | Meaning | Default |
| --- | --- | --- |
| `SLANG_WORKERS` | threads that run coroutines at the same time | usable cores |
| `SLANG_MAX_THREADS` | most threads, with those that are blocked; `0` for no limit. At the limit, new tasks wait for a thread that computes; if every thread is blocked, the program stops with `RT0003` | 10,000 (1,000 on 32 bits) |
| `SLANG_WORKER_STACK_KB` | stack of each worker thread; `0` for what the system gives | 0 (1,024 on 32 bits) |
| `SLANG_NO_MONITOR` | `1` runs without the monitor thread; coroutines then watch the time themselves, and stuck ones are not replaced | 0 |
| `SLANG_SCHED_SEED` | any other number than 0 makes coroutines yield at random places, to find mistakes in their order | 0 |
| `SLANG_EXIT_TIMEOUT_MS` | how long the program waits for the destructors of detached coroutines after `main` has returned; `0` for not at all, `-1` for as long as it takes | 5,000 |
| `SLANG_EXIT_REPORT_MS` | after how long it tells on standard error that it waits; at the end of the wait if that comes first | 3,000 |
| `SLANG_EXIT_DETAIL` | what it tells: `count` how many coroutines there are, `list` also where each was started and what it waits for, `calls` also the calls that each is in | `list` |
| `SLANG_RACE_RUNTIME` | `1` lets a program built with `--race` look for races in the runtime too, for work on the runtime; it then misses some of the program's own | not set |

A program sets the three about its end itself with `process.set_exit_wait(...)`; the environment wins.
