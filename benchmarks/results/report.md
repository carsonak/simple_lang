# Benchmark report (first results, 7a)

Median of 5 runs after one warm-up, peak memory, from `benchmarks/kernels/compare.py`
on one x86-64 machine (4 cores, WSL2). simple_lang built with `-O3`, Rust with fat LTO,
Go with its defaults. Every language prints the same output for each kernel; the script
stops otherwise. Numbers are for comparison on one machine, not absolute.

| Kernel | simple_lang | Go | Rust |
| --- | --- | --- | --- |
| big | 0.180 s, 4 MB | 0.038 s, 4 MB | 0.046 s, 2 MB |
| bignum | 1.363 s, 7 MB | 0.393 s, 9 MB | 1.471 s, 5 MB |
| chan | 0.685 s, 4 MB | 0.256 s, 2 MB | 0.125 s, 2 MB |
| json | 2.506 s, 706 MB | 1.934 s, 246 MB | 0.969 s, 244 MB |
| loop | 1.165 s, 4 MB | 1.048 s, 2 MB | 1.165 s, 2 MB |
| map | 0.407 s, 106 MB | 0.643 s, 97 MB | 0.484 s, 104 MB |
| region_json | 0.726 s, 473 MB | 0.881 s, 103 MB | 0.347 s, 184 MB |
| slice | 0.531 s, 12 MB | 0.783 s, 29 MB | 0.590 s, 10 MB |
| sort | 0.007 s, 4 MB | 0.011 s, 4 MB | 0.004 s, 3 MB |
| spawn | 40.498 s, 4 MB | 0.399 s, 8 MB | 0.534 s, 3 MB |
| strs | 0.207 s, 4 MB | 0.951 s, 8 MB | 0.448 s, 2 MB |
| vecpush | 1.312 s, 19 MB | 2.665 s, 44 MB | 0.179 s, 10 MB |

The target is Rust's speed and at least Go's. Ahead of or level with Go: loop, map,
region_json, slice, sort, strs, vecpush. Ahead of or level with Rust: loop, map, slice,
strs, bignum.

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
- **json**, **region_json** memory (3–5× Go and Rust): a parsed object is a
  `HashMap![String, JsonValue]` with its own table, and `JsonValue` is larger than 40
  bytes. Planned (6a step 12, deferred): `JsonValue` of at most 40 bytes and objects of
  up to 8 entries kept as a list. Time: json reads the 13.5 MB file three times; parsing
  is 1.3× Go, 2.6× Rust.
- **vecpush** (7× Rust): Rust's loop is vectorised after inlining `push`; ours keeps a
  capacity check per element. To look at in 6b with the profile.

## How to repeat

```sh
mise run bench:count            # instruction counts against benchmarks/kernels/baseline.json
python3 benchmarks/kernels/compare.py --runs 5   # times and memory; add --languages slang,go,rust,python
```
