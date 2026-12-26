//@ rule: warn.unreachable
//@ flags: --deny-warnings
fun f(n: i64) -> i64 {
    for i <- 0..n {
        if i == 2 {
            println("before break");
            break;
        }
        println(i);
    }
    if n < 0 {
        panic("negative");
    }
    for {
        if n >= 0 { break; }
    }
    :outer for {
        for _ <- 0..2 {
            break :outer;
        }
    }
    return n;
}
fun main() { println(f(3)); }
