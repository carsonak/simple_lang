extern "C" fun labs(n: i64) -> i64;
@[unsafe]
pub fun size(n: i64) -> i64 { return labs(n); }
