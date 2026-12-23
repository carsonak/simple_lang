//@ rule: fun.c_vectors
@[layout(c)]
struct Lanes { all: Simd![f32, 4]; }

extern "C" fun wide(v: Simd![u64, 4]) -> i32; //~ S0067
extern "C" fun narrow(v: Simd![u8, 2]) -> i32; //~ S0067
extern "C" fun inside(v: Lanes) -> i32; //~ S0067
extern "C" fun given() -> Simd![u64, 8]; //~ S0067
fun main() {}
