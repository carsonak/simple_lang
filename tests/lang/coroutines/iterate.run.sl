//@ rule: op.iter
//@ matrix: workers=1,2,4,64 monitor=on,off
//@ matrix: workers=1 seed=1,2,3
/// A `next` may wait.
struct Received {
    from: Chan![i64];
    left: i64;

    pub fun next(self: *mut Self) -> Option![i64] {
        if self.left == 0 {
            return Option![i64].None;
        }
        self.left -= 1;
        return Option![i64].Some(<-self.from * 10);
    }
}

fun send(to: Chan![i64]) {
    for i <- 0..3 {
        to <- i;
    }
}

fun main() {
    const ch = Chan![i64](cap: 1);
    const task = cor send(ch);
    for i, x <- Received.{ from: ch, left: 3 } {
        println(f"{i} {x}");
    }
    wait task;
}
