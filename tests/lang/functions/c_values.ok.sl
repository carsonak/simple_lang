//@ rule: fun.c_values
@[layout(C)]
struct Lanes { all: Simd![f32, 4]; }

@[layout(C)]
struct Named { id: i32; name: RawPtr; small: [3]u8; next: *i32; }

packed struct Flags { on: bool; mode: u7; }

enum Level { Low, High(i32) }

extern "C" fun text(s: RawPtr, length: usize) -> i32;
extern "C" fun choice(out: *mut Level);
extern "C" fun maybe(n: *Option![i32]) -> i32;
extern "C" fun numbers(a: u8, b: i128, c: f32, d: char, e: bool) -> f64;
extern "C" fun named(n: Named) -> Named;
extern "C" fun flags(f: Flags) -> i32;
extern "C" fun full(v: Simd![u64, 2]) -> Simd![f32, 4];
extern "C" fun wide(v: *Simd![u64, 4]) -> i32;
extern "C" fun inside(v: *Lanes) -> i32;
fun main() {}
