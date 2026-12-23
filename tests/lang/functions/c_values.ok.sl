//@ rule: fun.c_vectors
@[layout(c)]
struct Lanes { all: Simd![f32, 4]; }

extern "C" fun full(v: Simd![u64, 2]) -> Simd![f32, 4];
extern "C" fun wide(v: *Simd![u64, 4]) -> i32;
extern "C" fun inside(v: *Lanes) -> i32;
fun main() {}
