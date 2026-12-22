//@ rule: coroutine.wait
//@ matrix: workers=1,2,4,64 monitor=on,off
fun nest(n: i64) -> i64 {
    if n <= 0 { return 0; }
    const t = cor nest(n - 1);
    return (wait t) + 1;
}

fun main() {
    const t = cor nest(1000);
    println(wait t);
}
