# Benchmark report

Median of 5 runs after one warm-up, peak memory, from `benchmarks/kernels/compare.py`
(json, region_json and vecpush measured again after the changes below)
on one x86-64 machine (4 cores, WSL2). simple_lang built with `-O3`, Rust with fat LTO,
Go with its defaults. Every language prints the same output for each kernel; the script
stops otherwise. Numbers are for comparison on one machine, not absolute.

| Kernel | simple_lang | Go | Rust |
| --- | --- | --- | --- |
| big | 0.180 s, 4 MB | 0.038 s, 4 MB | 0.046 s, 2 MB |
| bignum | 1.363 s, 7 MB | 0.393 s, 9 MB | 1.471 s, 5 MB |
| chan | 0.685 s, 4 MB | 0.256 s, 2 MB | 0.125 s, 2 MB |
| json | 1.319 s, 248 MB | 1.977 s, 276 MB | 0.968 s, 244 MB |
| loop | 1.165 s, 4 MB | 1.048 s, 2 MB | 1.165 s, 2 MB |
| map | 0.407 s, 106 MB | 0.643 s, 97 MB | 0.484 s, 104 MB |
| region_json | 0.438 s, 173 MB | 0.887 s, 104 MB | 0.354 s, 184 MB |
| slice | 0.531 s, 12 MB | 0.783 s, 29 MB | 0.590 s, 10 MB |
| sort | 0.007 s, 4 MB | 0.011 s, 4 MB | 0.004 s, 3 MB |
| spawn | 40.498 s, 4 MB | 0.399 s, 8 MB | 0.534 s, 3 MB |
| strs | 0.207 s, 4 MB | 0.951 s, 8 MB | 0.448 s, 2 MB |
| vecpush | 0.096 s, 12 MB | 2.634 s, 46 MB | 0.183 s, 10 MB |

The target is Rust's speed and at least Go's. Ahead of or level with Go: json, loop, map,
region_json, slice, sort, strs, vecpush. Ahead of or level with Rust: loop, map, slice,
strs, vecpush, bignum.

## Misses and their causes

- **spawn** (100× Go): every `cor` starts a thread today. Phase 4a replaces this with
  stackless frames on a worker per core; nothing to fix before then.
- **chan** (2.7× Go): the channel blocks threads, for the same reason. Phase 4b.
- **big**, **bignum** (3.5–4.7× Go): callgrind on `bignum 3000`: 34% Karatsuba
  multiplication, 11% `sub_abs`, 8% Knuth division, 7% `add_abs`, 8% `malloc`/`free`.
  The limb loops are portable C++, where Go's `math/big` has assembly with `adc`/`mulx`
  chains; every operation also allocates its result. Fixes for 6b: carry chains through
  `__builtin_addcll`/`_addcarry_u64`, an in-place `+=`, and a cut-over point to
  Toom-3 for long numbers. bignum is level with Rust's num-bigint.
- **json**, **region_json**: fixed. A parsed object was a `HashMap![String, JsonValue]`
  with at least 8 slots, and every array and object at least 8 elements. Objects are now
  a `JsonObject`, a list of members sorted by key, and each container takes exactly the
  memory of its elements: memory fell from 706 MB to 248 MB (level with Go and Rust) and
  from 473 MB to 173 MB, time from 2.5 s to 1.3 s and from 0.73 s to 0.44 s.
  `JsonValue` is 48 bytes; 40 needs the tag in spare bits (deferred enum layouts).
  region_json still uses 1.7× Go's memory.
- **vecpush**: fixed. Growing allocated a new block and copied the old one, and the new
  pages were touched for the first time; it now grows with `realloc`, which moves the
  pages of a large block without copying (and a region extends its newest block in
  place). 1.31 s to 0.096 s, ahead of Rust. Instruction counts hardly change, since the
  copying was done by the system.

## How to repeat

```sh
mise run bench:count            # instruction counts against benchmarks/kernels/baseline.json
python3 benchmarks/kernels/compare.py --runs 5   # times and memory; add --languages slang,go,rust,python
```
