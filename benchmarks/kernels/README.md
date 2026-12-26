# Kernels

Small programs, each written the same way in simple_lang, Go, Rust and Python.
Each one works one part of the language or its library, and all versions print the
same result.

| Kernel | What it does |
| --- | --- |
| `big` | adds to a `bigint` 100,000 times |
| `bignum` | computes 280,000 digits of pi, a harmonic sum of 2,000 fractions, and a power modulo a prime |
| `chan` | sends 3,000,000 integers through a channel |
| `coro` | runs 10,000 work items through a producer, `select` dispatcher, semaphore-bounded workers, and collector |
| `fan` | sends 1,000,000 integers through 1 producer, 100 workers, and 1 collector |
| `idle` | parks 1,000,000 tasks (100,000 in Python) on one channel until it closes (measures peak RSS) |
| `json` | reads a file of 13.5 MB three times |
| `locks` | runs 1,000,000 short `Mutex` critical sections across 100 tasks |
| `loop` | does arithmetic 500,000,000 times |
| `loop_modules` | is `loop` split over modules, only in simple_lang |
| `map` | puts 2,000,000 integers in a hash map and looks them up |
| `pingpong` | exchanges 1,000,000 round trips between 2 tasks over two unbuffered channels |
| `region_json` | writes 200,000 records as JSON, reads them back in a region, sorts and summarises them |
| `slice` | sums 1,000,000 integers 1,000 times |
| `sort` | sorts 50,000 integers with the standard library |
| `spawn` | starts 500,000 tasks and waits for each |
| `strs` | formats 5,000,000 strings |
| `vecpush` | fills growing arrays 100 times |

In Rust, `big`, `bignum`, `coro`, `fan`, `idle`, `json`, `locks`, `pingpong`, `region_json`, and `spawn` need crates (`num-bigint`, `serde_json` and `tokio`),
since its standard library has no big integers, no JSON and no tasks. Cargo builds them
from `rust/Cargo.toml`, in the exact versions of `Cargo.lock`, and downloads the crates
the first time. `CARGO_HOME` says where they are kept. Without Cargo these are
left out. `rustc` alone builds the others.

`loop_modules` must take as many instructions as `loop`: a call to another module costs
nothing.

Both scripts need a release build (`cmake --preset release`, then
`cmake --build --preset release`), or the path of a compiler after `--slangc`.

## Is a change slower?

```sh
mise run bench:count
```

This counts the instructions that the simple_lang kernels run on small inputs, with
valgrind. Counts repeat from run to run, so a loss of a few percent shows. The check
fails when a kernel takes over 3% more than `baseline.json` says. If the cost is
intended, or if a count fell, store the new counts with
`benchmarks/kernels/count.py --update` and say why in the commit.

Counts depend on the processor and on the versions of LLVM and libc. On another
machine, store counts from a commit you trust first, and do not commit those.

`chan`, `coro`, `fan`, `idle`, `locks`, `pingpong`, and `spawn` run on several threads and are not counted: how often a thread
waits changes from run to run.

## How does it compare?

```sh
mise run bench:compare map sort
```

This prints the median time of ten runs after a warm-up, half the distance between
the slowest and the fastest run, and the most memory used. Run it on an idle
machine. `compare.py --languages slang,go,rust,python` adds Python, which takes long.
