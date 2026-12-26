# Benchmark report

Every language prints the same output for each kernel; `benchmarks/kernels/compare.py`
stops otherwise. `simple_lang` is built with `-O3 --deny-warnings`, Rust with fat LTO,
and Go with its defaults. Numbers are for comparison on one machine, not absolute.

## Coroutines, channels, and locks

Median of 10 runs after one warm-up, half-spread (`±`), and peak RSS on an idle 4-core
x86-64 machine (AMD EPYC, Linux 7.0.0-56-generic; `slangc 0.2.0` at commit `08623d4`,
Go 1.27.4, Rust 1.100.0 with `tokio 1.55.0`, Python 3.15.3). `idle` parks 1,000,000
tasks in compiled languages and 100,000 in Python (printing fixed `"ok"`).

### All 4 cores

| Kernel | simple_lang | Go | Rust (`tokio`) | Python (`asyncio`) |
| --- | --- | --- | --- | --- |
| coro | 0.026 s ±0.012, 6 MB | 0.021 s ±0.011, 7 MB | 0.031 s ±0.030, 8 MB | 0.286 s ±0.052, 26 MB |
| pingpong | 0.791 s ±0.214, 4 MB | 0.822 s ±0.075, 2 MB | 0.694 s ±0.106, 3 MB | 12.329 s ±0.591, 19 MB |
| fan | 0.352 s ±0.084, 4 MB | 0.365 s ±0.073, 2 MB | 0.896 s ±0.162, 3 MB | 3.642 s ±0.166, 20 MB |
| locks | 0.145 s ±0.042, 4 MB | 0.051 s ±0.016, 2 MB | 0.241 s ±0.046, 3 MB | 0.764 s ±0.091, 19 MB |
| idle | 1.659 s ±0.300, 439 MB | 6.941 s ±4.148, 2625 MB | 1.055 s ±0.177, 377 MB | 1.977 s ±0.198, 157 MB |
| spawn | 0.371 s ±0.099, 4 MB | 0.669 s ±0.241, 8 MB | 0.223 s ±0.019, 3 MB | 4.470 s ±0.158, 19 MB |
| chan | 0.409 s ±0.082, 4 MB | 0.365 s ±0.134, 2 MB | 0.602 s ±0.557, 2 MB | 4.175 s ±0.265, 19 MB |

### Single worker (`SLANG_WORKERS=1`, `GOMAXPROCS=1`, `TOKIO_WORKER_THREADS=1`)

| Kernel | simple_lang | Go | Rust (`tokio`) |
| --- | --- | --- | --- |
| coro | 0.022 s ±0.009, 5 MB | 0.019 s ±0.005, 3 MB | 0.024 s ±0.007, 8 MB |
| pingpong | 0.416 s ±0.134, 4 MB | 0.753 s ±0.130, 2 MB | 0.352 s ±0.018, 3 MB |
| fan | 0.278 s ±0.163, 5 MB | 0.234 s ±0.027, 2 MB | 0.590 s ±0.056, 3 MB |
| locks | 0.091 s ±0.010, 5 MB | 0.021 s ±0.005, 2 MB | 0.211 s ±0.180, 3 MB |
| idle | 1.241 s ±0.179, 439 MB | 5.965 s ±1.340, 2630 MB | 1.186 s ±0.186, 377 MB |
| spawn | 0.246 s ±0.044, 4 MB | 0.518 s ±0.198, 7 MB | 0.152 s ±0.035, 3 MB |
| chan | 0.241 s ±0.130, 4 MB | 0.210 s ±0.039, 2 MB | 1.157 s ±0.536, 2 MB |

Highlights:

- **`idle`**: 439 MB peak RSS for 1,000,000 waiting tasks (~439 B/task, 6.0× less than
  Go's 2,625 MB and 4.2× faster). Massif shows 54% coroutine frames, 34% task
  descriptors (`FrameMemory::allocate`), and 7.5% the `Vec![Task![()]]` handle array.
- **`pingpong`** and **`fan`**: faster than Go on 4 cores (and 1.8× faster than Go on
  single-worker `pingpong`), within 1.14× of Rust on `pingpong` and 2.5× faster than
  Rust (`tokio::sync::Mutex<mpsc::Receiver>`) on `fan`.
- **`coro`** and **`chan`**: level with Go (within spread) and ahead of Rust.
- **`spawn`**: 1.8–2.1× faster than Go (down from 40.5 s before stackless coroutines to
  0.371 s), 1.62–1.66× Rust (`tokio`).

## Compute, collections, and serialization

Median of 5 runs after one warm-up, peak memory, from an earlier snapshot on one 4-core
x86-64 machine (WSL2).

| Kernel | simple_lang | Go | Rust |
| --- | --- | --- | --- |
| big | 0.180 s, 4 MB | 0.038 s, 4 MB | 0.046 s, 2 MB |
| bignum | 1.363 s, 7 MB | 0.393 s, 9 MB | 1.471 s, 5 MB |
| json | 1.319 s, 248 MB | 1.977 s, 276 MB | 0.968 s, 244 MB |
| loop | 1.165 s, 4 MB | 1.048 s, 2 MB | 1.165 s, 2 MB |
| map | 0.407 s, 106 MB | 0.643 s, 97 MB | 0.484 s, 104 MB |
| region_json | 0.438 s, 173 MB | 0.887 s, 104 MB | 0.354 s, 184 MB |
| slice | 0.531 s, 12 MB | 0.783 s, 29 MB | 0.590 s, 10 MB |
| sort | 0.007 s, 4 MB | 0.011 s, 4 MB | 0.004 s, 3 MB |
| strs | 0.207 s, 4 MB | 0.951 s, 8 MB | 0.448 s, 2 MB |
| vecpush | 0.096 s, 12 MB | 2.634 s, 46 MB | 0.183 s, 10 MB |

The target is Rust's speed and at least Go's. Ahead of or level with Go: `coro`,
`pingpong`, `fan`, `idle`, `spawn`, `chan`, `json`, `loop`, `map`, `region_json`,
`slice`, `sort`, `strs`, `vecpush`. Ahead of or level with Rust: `coro`, `pingpong`,
`fan`, `locks`, `chan`, `loop`, `map`, `slice`, `strs`, `vecpush`, `bignum`.

## Misses and their causes

- **`locks`** (2.8× Go at 4 cores, 4.3× Go at 1 worker; 1.7–2.3× faster than Rust
  `tokio::sync::Mutex`): `callgrind` on 50,000 lock/unlock cycles (~514 instructions per
  lock) shows 22% in `FrameMemory::allocate`/`free` (allocating and freeing a coroutine
  frame for `Mutex.lock()` on every call even when uncontended), 26% in coroutine frame
  resume/dispatch (`bump$coro.resume` + `Mutex.lock$coro.resume`), and 36% in
  `LockOperation`/`Mutex` runtime calls (`acquire_or_link` 8.5%, `LockOperation::start`
  8.3%, `LockOperation::finish` 5.7%, `slang_rt_mutex_lock_start` 5.7%, `Mutex::release`
  5.4%, `slang_rt_mutex_lock_finish` 2.9%). Candidate fixes: single-atomic uncontended
  fast path before suspending plus coroutine frame elision (HALO).
- **`spawn`** (1.62–1.66× Rust `tokio`, 1.8–2.1× faster than Go): `callgrind` on 50,000
  sequential spawn+wait cycles (~1,688 instructions per task) shows 13.0% in cycle
  detection on every `wait` (`follow_waits` 10.0%, `stop_if_in_circle` 3.1%), 29% in
  worker turn/ready-queue dispatch (`run_turn` 6.9%, `ReadyQueue::take`/`add_next` 8.1%,
  `find_task` 4.2%, `submit` 4.3%, `run_tasks` 3.3%, `work_was_added` 2.3%), 15% in
  task/frame lifecycle (`Task::finish` 5.0%, `FrameMemory` 7.5%, `new_task` 2.7%), and
  10% in join linking (`link_joiner`, `JoinOperation::start`/`finish`, `begin_wait`).
  Candidate fixes: deferring cycle checks until a task actually parks on a waiting peer
  and shortening the uncontended spawn/join path.
- **`big`, `bignum`** (3.5–4.7× Go): callgrind on `bignum 3000`: 34% Karatsuba
  multiplication, 11% `sub_abs`, 8% Knuth division, 7% `add_abs`, 8% `malloc`/`free`.
  The limb loops are portable C++, where Go's `math/big` has assembly with `adc`/`mulx`
  chains; every operation also allocates its result. Fixes: carry chains through
  `__builtin_addcll`/`_addcarry_u64`, in-place `+=`, reusable scratch buffers, and
  divide-and-conquer `to_string`. `bignum` is level with Rust's `num-bigint`.
- **`json`, `region_json`**: fixed earlier (`JsonObject` sorted list, exact container
  sizing). `JsonValue` is 48 bytes; 40 needs niche tagging in compact enum layouts.
  `region_json` still uses 1.7× Go's memory.
- **`vecpush`**: fixed earlier (`realloc` in-place growth); ahead of Go and Rust.

## How to repeat

```sh
mise run bench:count            # instruction counts against benchmarks/kernels/baseline.json
python3 benchmarks/kernels/compare.py --runs 10 --languages slang,go,rust,python coro pingpong fan locks idle spawn chan
SLANG_WORKERS=1 GOMAXPROCS=1 TOKIO_WORKER_THREADS=1 python3 benchmarks/kernels/compare.py --runs 10 --languages slang,go,rust coro pingpong fan locks idle spawn chan
```
