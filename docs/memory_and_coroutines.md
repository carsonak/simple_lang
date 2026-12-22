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
- **Containers**: `Vec`, `List`, `Deque`, `BinaryHeap`, `HashMap`, and `HashSet` remember the region that was active when they were created and keep allocating from it; created outside any region, they use the heap. Their elements are still destroyed normally. Such a container must not outlive its region: using it afterwards traps (`RT0002`). Std code reaches the region through the `active_region()` builtin, usually wrapped in `core.Arena`.
- **Boundaries**: A spawned coroutine starts without a region unless one is passed with `cor f@(region: r)(...)`, because regions are not thread-safe. Calls through function values follow the same rule as other calls.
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
|---|---|---|
| **Scoped / Nested** | `{ ... }`, `region { ... }`, `for ... finally { ... }` | Deterministic reverse-lexical `Drop` hook (`fun drop(self: *mut Self)`) on every block exit (acts like Python `with`; no `defer` keyword). Zero heap tracking. |
| **Ad-hoc Cleanup / FFI** | `ScopeGuard` (`guard(...)`) | Stdlib RAII handle running an explicit rollback closure on scope exit. |
| **Trees** | owned fields, `Vec![T]`, `Option![Owned![T]]` | One owner per value, so no cycles and nothing to count or trace. |
| **Cyclic Graphs** | a `region` block and `*T` links (`r.alloc(value) -> *T`, `Cell`, `RefCell`) | Nodes point at each other freely; the whole graph is freed when the region ends. No reference counts and no cycle detection. |
| **Small Shared Objects** | `Rc![T]`, `Arc![T]`, `Arc![Mutex![T]]` | Reference counts only where written, with no cycle collector: a cycle of `Rc` leaks, so cyclic data belongs in a region. |

---

## 5. Call-Site `cor` & Dual-Entry Stackless Coroutines

Instead of Python/JS "function coloring" (`async fn` vs `fn`), **every function in `simple_lang` is declared with `fun`**:

- Calling `foo(x)` executes synchronously on the caller's stack/frame.
- Calling `const t = cor foo(x);` launches `foo` as a concurrent coroutine task returning a first-class **`Task![T]`**:
  - `wait t` consumes `t`, suspends the calling coroutine (giving its worker thread back) until `t` completes, and yields `T`.
  - `t.is_done()`, `t.cancel()`, `t.detach()` (`cancel` and `detach` also consume `t`).
  - `yield;` cooperatively yields the current coroutine to the scheduler.
  - Structured combinators: `Task.all(tasks)`, `Task.race(tasks)`, and `Task.opts(...)`.
  - **Cancel-on-drop**: Dropping an un-waited, un-detached `Task![T]` cancels the child cooperatively and awaits its deterministic `Drop` cleanup before returning (without blocking a worker thread).

### Dual-Entry LLVM Lowering (`llvm.coro.*`) & M:N Scheduler

To support both zero-overhead synchronous calls and separate `.slmod` module compilation (even across function pointers and interfaces):

1. Every `fun` that may suspend (directly, via `wait`/`yield`, or via function value / interface calls) lowers to both a plain direct entry (stack-only, zero heap coroutine frame when called normally) and a **`$coro` stackless state-machine entry** lowered via `llvm.coro.id` / `llvm.coro.begin` / `llvm.coro.split` (96-byte embedded `SlangTask` header + frame, allocated from per-worker size-class free lists). A function that never waits but contains a loop gets the `$coro` entry too when something starts it with `cor`, so that its loops can yield and be cancelled; ordinary calls run the plain entry, which has no checks. Other functions emit only the plain entry.
2. **M:N Work-Stealing Scheduler & Monitor**: Workers default to usable CPU cores (`SLANG_WORKERS=n` overrides) and start on demand (a program without coroutines starts zero worker threads). Every loop of a coroutine asks the runtime from time to time whether to yield or stop, inner loops included. All loops of a nest share one budget of turns, so hot loops run in long stretches without a check and still vectorize; `lib/codegen/coro_loops.hpp` describes how, and states the longest time between two checks. These checks pair with a monitor thread (`SLANG_NO_MONITOR=1` disables) that hands off a stalled worker's run queue after 20 ms and reports long-running plain helpers in checked builds.
3. **Runtime Safety Defaults**: Spare worker threads are capped by default at `10,000` on 64-bit (`1,000` on 32-bit, with `1,024` KB default worker stacks) to avoid exhausting OS thread/virtual-address limits on runaway blocking FFI; both are configurable via `SLANG_MAX_THREADS` (`0` = unlimited) and `SLANG_WORKER_STACK_KB`. `SLANG_SCHED_SEED=n` enables deterministic single-worker interleaving.
