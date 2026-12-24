//@ rule: move.use_after
// Code that no path reaches is checked too: after a loop that only 'return' leaves, and after a
// 'match' or an 'if' whose every way returns.
fun take(s: String) { println(s); }
fun by_loop(n: i64) -> i64 {
    var i = 0;
    const kept = String("finally");
    for {
        i += 1;
        if i == n { return i; }
    } finally {
        take(move kept);
    }
}
fun by_match(n: Option![i64]) -> i64 {
    match n { Some(v) => { return v; }, None => { return -1; } }
}
fun by_if(b: bool) -> i64 {
    if b { return 1; } else { return 2; }
}
fun main() { println(f"{by_loop(3)} {by_match(Option.Some(4))} {by_match(Option.None)} {by_if(true)}"); }
