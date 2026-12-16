//@ rule: unsafe.raw
extern "C" fun abs(x: i32) -> i32;
@[unsafe] fun f(p: *i64, n: usize) -> i64 { _ = abs(1); return ptr_read![i64](p as RawPtr) + (n as *i64).*; }
fun g() -> i64 { const x = 1; return f(x.&, 0); }
