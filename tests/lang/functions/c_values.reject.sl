//@ rule: fun.c_values
@[layout(c)]
struct Lanes { all: Simd![f32, 4]; }

@[layout(c)]
struct Named { id: i32; name: str; }

enum Level { Low, High(i32) }

extern "C" fun text(s: str) -> i32; //~ S0067
extern "C" fun list(s: []i32) -> i32; //~ S0067
extern "C" fun maybe(n: Option![i32]) -> i32; //~ S0067
extern "C" fun choice() -> Level; //~ S0067
extern "C" fun pair(p: (i32, i32)) -> i32; //~ S0067
extern "C" fun callback(f: fun(i32) -> i32) -> i32; //~ S0067
extern "C" fun large(n: bigint) -> i32; //~ S0067
extern "C" fun bits(n: u256) -> i32; //~ S0067
extern "C" fun named(n: Named) -> i32; //~ S0067
extern "C" fun wide(v: Simd![u64, 4]) -> i32; //~ S0067
extern "C" fun narrow(v: Simd![u8, 2]) -> i32; //~ S0067
extern "C" fun inside(v: Lanes) -> i32; //~ S0067
extern "C" fun lists(v: [2][]i32) -> i32; //~ S0067
fun main() {}
