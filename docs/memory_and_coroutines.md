# `simple_lang` Memory Model & Coroutines Architecture

`simple_lang` achieves deterministic, GC-free safety and Go-like concurrency through **isolated-by-default value semantics**, **generational arena `Region`s**, **`Drop`-driven deterministic cleanup**, and **dual-entry stackless LLVM coroutines**.

---

## 1. Isolated-by-Default Ownership & Cache-Local Block Arenas

Values in `simple_lang` are **isolated by default** (there is no `isolated` keyword): structs and primitives move by value (`move` transfers ownership and invalidates the source binding statically), preventing shared-mutable data races without programmer annotations. Returning or yielding a local moves it implicitly; other by-value uses of an owning local need `move`, and numbers (`bigint`, `bigrat`, `bigfloat`) and shared handles (`Chan![T]`, `RcRegion`, `ArcRegion`) are duplicated instead. The full rules are in `specification.md` §5, "Ownership & `move`".

Destructors run through per-scope cleanups: every exit from a block (fallthrough, `return`, `?`, `break`, `continue`, `yield`) destroys the values still owned there, newest first, after running the `finally` blocks of the loops it leaves. A local moved on only some paths carries a runtime ownership flag, so it is destroyed exactly once.

For cyclic structures, variable-length ASTs/graphs, and batch temporary allocations with strong L1/L2 spatial locality, `simple_lang` provides **`Region` arenas**:

### Block Arenas & Inherited Allocator Context
```text
region work(capacity: 65_536) {
    let graph = build_graph(inputs); // inherits `work` automatically!
    let summary = export_summary@(region: outer_r)(graph); // explicit override
    yield summary;
} // `work` and every object inside it drop deterministically in O(1)
```

- Opening `region { ... }` or `region r(capacity: N) { ... }` sets `r` as the active bump arena for that lexical scope.
- A region stays in the block that declares it: it cannot be returned, stored, moved, or sent (`S0039`). It is lent to a call with `f@(region: r)(...)` or as a `*Region` argument.
- **What uses a region**: `Type(...)`, `Type.new(...)`, `f"..."`, and closures written directly in a region block use that region. Inside a function, they use the region the caller passed, or else the heap.
- **Calls pass nothing by default**: a call hands over a region only when it says `f@(region: r)(...)`. A function hands on its own with `f@(region: active_region())(...)`.
- **Leaving a region**: a `String`, `Vec`, `Deque`, `HashMap`, or a struct, enum, or tuple holding one is copied out of the region when `yield`, `return`, or `?` takes it out of the block, and when it is assigned to a variable declared outside the block. The copy goes to the region the destination lives in; a place reached through a pointer or slice gets the heap. Values already in the destination's memory are not copied, so such a move stays $O(1)$. References (`str`, `*T`, slices) are never copied: they do not own what they point to.
- **Not yet checked**: moving a region value into a longer-lived container with a call (`outer.push(move s)`), and sending a closure or `Any` that holds region memory out of its block, leave dangling data. Using a container afterwards traps (`RT0002`); the reference checks of the next stage reject the rest.
- **Containers**: `Vec`, `List`, `Deque`, `BinaryHeap`, `HashMap`, and `HashSet` remember the region that was active when they were created and keep allocating from it; created outside any region, they use the heap. Their elements are still destroyed normally. Such a container must not outlive its region: using it afterwards traps (`RT0002`). Std code reaches the region through the `active_region()` builtin, usually wrapped in `core.Arena`.
- **Boundaries**: A spawned coroutine starts without a region unless one is passed with `cor f@(region: r)(...)`, because regions are not thread-safe. Calls through function values follow the same rule as other calls.
- **Call-Site Region (`@`)**: To have a helper place what it returns in a chosen arena, callers write `foo@(region: target_r)(args)`.
- **First-Class `Region` Handles**: `Region.new()` and `Region.with_capacity(n)` allow storing and passing arenas explicitly across data structures, APIs, and channels.

---

## 2. Slab Allocation, Superblocks & `MADV_DONTNEED` Safety

Under the hood, a `Region` is backed by geometrically scaled power-of-two slab classes (`256 B .. 256 KB`) carved from OS superblocks:

1. **Worker-Thread LIFO Slab Pools**: Coroutine scheduler workers maintain thread-local LIFO free lists per size class, turning almost all region allocations and frees into cache-hot pointer pops without touching global locks.
2. **Typed Object Pools (`r.pool![T]()`)**: Pack homogeneous objects (`T`) at exact `sizeof(T)` stride with zero per-object headers for maximum cache-line density, plus optional region-local free lists for mutable dynamic collections (trees, hash maps, ring buffers).
3. **Zero-Cost Bulk Reclamation**: Dropping a `Region` frees all its slabs back to the worker pool in $O(1)$ without running per-node destructors (unless elements opt into tracked `Drop`). Large multi-page superblocks return unused physical pages lazily via `madvise(MADV_DONTNEED)`, ensuring OS zero-fill protection on reuse.

---

## 3. Generational Fat Pointers & Static Dominance Elision

Non-owning references allocated inside a `Region` use **fat pointers** pairing a raw payload pointer with a 64-bit descriptor metadata word:

- **Descriptor Layout**: Bits `[63:8]` hold a **56-bit generation counter** (`0` is permanently reserved as the tombstone generation); bits `[7:0]` encode flags (tombstone, frozen/immutable bit, inline/heap origin).
- **Type-Stable Descriptor Slabs**: Region Header / Descriptor metadata live in type-stable pages separate from mutable payloads so stale pointers always read valid descriptor memory without wild segfaults.
- **2-Instruction Runtime Fallback & LLVM Elision**:
  - At use time, checking a region pointer requires comparing the pointer's stored generation against the `RegionHeader` generation (two non-atomic instructions on single-coroutine arenas).
  - The compiler's **static lifetime and dominance verification pass** proves when a `Region` dominates a dereference, eliding the runtime check completely and attaching LLVM `noalias` and `dereferenceable` attributes so LLVM optimizes loops as raw C pointers.

---

## 4. Nested & Overlapping Lifetimes (Without Heap Tracing or Cycle Leaks)

| Lifetime Pattern | Construct | Mechanism & Complexity |
|---|---|---|
| **Scoped / Nested** | `{ ... }`, `region { ... }`, `for ... finally { ... }` | Deterministic reverse-lexical `Drop` hook (`fun drop(self: *mut Self)`) on every block exit (acts like Python `with`; no `defer` keyword). Zero heap tracking. |
| **Ad-hoc Cleanup / FFI** | `ScopeGuard` (`guard(...)`) | Stdlib RAII handle running an explicit rollback closure on scope exit. |
| **Overlapping Cyclic Graphs (Local)** | `RcRegion` / `WeakRegion` | Reference count lives on the **Region Header**, *not* internal nodes. Doubly-linked lists and graphs use `*T` inside the region (zero internal cycles, zero per-node RC atomic/inc ops); the **last `RcRegion` lease to drop** reclaims the entire graph in $O(1)$. |
| **Overlapping Cyclic Graphs (Multi-Coro)** | `r.freeze() -> ArcRegion` | Freezes a populated `Region` as deeply immutable and shares it lock-free across coroutines; the last `ArcRegion` lease frees the whole graph in $O(1)$. |
| **Small Shared Objects** | `Rc![T]`, `Arc![T]`, `Arc![Mutex![T]]`, `Weak![T]` | Lightweight stdlib ref-counted handles when a full region isn't needed (`T` immutable by default to rule out object-level cycles). |

---

## 5. Call-Site `cor` & Dual-Entry Stackless Coroutines

Instead of Python/JS "function coloring" (`async fn` vs `fn`), **every function in `simple_lang` is declared with `fun`**:

- Calling `foo(x)` executes synchronously on the caller's stack/frame.
- Calling `let t = cor foo(x);` launches `foo` as a concurrent coroutine task returning a first-class **`Task![T]`**:
  - `t.wait()` -> awaits completion and yields `T` (or `Option![T]`/`Result![T, E]`).
  - `t.wait_timeout(dur)`, `t.is_done()`, `t.cancel()`, `t.detach()`.
  - Structured combinators: `Task.all(tasks)`, `Task.race(tasks)`, and `Task.opts(...)`.
  - **Cancel-on-drop**: Dropping an un-waited, un-detached `Task![T]` cancels the child cleanly and waits for its deterministic `Drop` cleanup before returning.

### Dual-Entry LLVM Lowering (`llvm.coro.*`)
To support both zero-overhead synchronous calls and separate `.slmod` module compilation (even across function pointers and interfaces):

1. Every `fun` that may suspend (directly, via `wait`, or via I/O) lowers to a **`$sync` direct entry** (stack-only, zero heap coroutine frame when called normally) and a **`$coro` stackless state-machine entry** lowered via `llvm.coro.id` / `llvm.coro.begin` / `llvm.coro.split` (typically 64–256 byte idle frames).
2. **Lazy Region Handles**: Coroutine frames lazily null-initialize region handles only if an arena is entered, keeping idle waiting tasks tiny.
3. **M:N Work-Stealing Scheduler & `sysmon`**: Preemptive cooperative yield checks at loop backedges pair with a `sysmon`-style monitor thread that wakes backup OS workers if a long compute coroutine stalls a shard.
