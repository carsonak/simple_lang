//@ rule: coroutine.deadlock
//@ trap: RT0026
//@ matrix: workers=1,2,4 monitor=on,off
fun forward(from: Chan![i64], to: Chan![i64]) { for v <- from { to <- v; } }
fun main() {
    const ch = Chan![i64]();
    const out = Chan![i64]();
    cor forward(ch.dup(), out.dup());
    ch <- 1;
    println(<-out);
    println(<-out); // nobody closes `ch`
}
