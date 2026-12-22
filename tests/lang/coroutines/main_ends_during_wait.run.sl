//@ rule: coroutine.main_ends
//@ timeout: 10
//@ matrix: workers=1,2,4,64 monitor=on,off

/// Prints when it is destroyed.
struct Goodbye {
    fun drop(self: *mut Self) { println("the receiver has cleaned up"); }
}

fun receive(started: Chan![bool], never: Chan![i64]) {
    const _g = Goodbye.{};
    started <- true;
    _ = <-never;
}

/// The detached task waits for a value that nobody sends, when `main` ends.
fun main() {
    const started = Chan![bool](cap: 1);
    const never = Chan![i64](cap: 1);
    cor receive(started, never);
    _ = <-started;
    println("main ends");
}
