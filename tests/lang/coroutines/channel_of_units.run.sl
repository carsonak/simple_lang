//@ rule: coroutine.wait
//@ matrix: workers=1,4
// Values without a size: received by one who waits, and through the buffer.
fun give(ch: Chan![()], count: i64) { for _ <- 0..count { ch <- (); } }
fun nothing() {}
fun main() {
    const direct = Chan![()]();
    const first = cor give(direct.dup(), 3);
    for _ <- 0..3 { _ = <-direct; }
    wait first;
    const buffered = Chan![()](cap: 4);
    give(buffered.dup(), 4);
    for _ <- 0..4 { _ = <-buffered; }
    wait cor nothing();
    println("received");
}
