//@ rule: warn.unused
//@ flags: --deny-warnings
fun f(n: i64) -> i64 {
    const _twice = n * 2;
    for _i <- 0..3 { println(n); }
    match Option![i64].Some(n) {
        Option.Some(_) => { return 1; },
        Option.None => { return 0; },
    }
}
// A parameter of a 'pub' function belongs to its callers, and needs no '_'.
pub fun g(unused: i64) {}
fun main() { println(f(1)); g(2); }
