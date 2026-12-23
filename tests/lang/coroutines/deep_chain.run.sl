//@ rule: coroutine.wait
//@ flags: -O0
//@ matrix: workers=1,4 monitor=on,off
fun chain(n: i64) -> i64 {
    if n <= 0 {
        yield;
        return 0;
    }
    return chain(n - 1) + 1;
}

fun main() {
    const t = cor chain(100000);
    println(wait t);
}
