//@ rule: warn.unused
//@ flags: --deny-warnings
fun f(n: i64) -> i64 {
    const twice = n * 2; //~ W0001
    for i <- 0..3 { println(n); } //~ W0001
    match Option![i64].Some(n) {
        Option.Some(v) => { return 1; }, //~ W0001
        Option.None => { return 0; },
    }
}
fun main() { println(f(1)); }
