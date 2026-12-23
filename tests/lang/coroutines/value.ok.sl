//@ rule: coroutine.value
fun work() -> i64 { return 1; }
fun f(c: Chan![i64]) -> i64 {
    select { const _x <- c { } c <- 2 { } }
    c <- 1; const t = cor work(); return wait t + <-c;
}
