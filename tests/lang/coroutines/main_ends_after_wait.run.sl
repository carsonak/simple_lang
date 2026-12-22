//@ rule: coroutine.main_ends
//@ timeout: 10
//@ matrix: workers=1,2,4,64 monitor=on,off

fun pause() { yield; }

/// Its destructor waits, and still runs to its end.
struct Goodbye {
    name: str;
    fun drop(self: *mut Self) {
        wait cor pause();
        println(f"{self.name} has cleaned up");
    }
}

fun serve(started: Chan![bool]) {
    const _g = Goodbye.{ name: "the server" };
    started <- true;
    for { yield; }
}

/// `main` has waited, and leaves a detached task behind that never ends.
fun main() {
    const started = Chan![bool](cap: 1);
    cor serve(started);
    _ = <-started;
    wait cor pause();
    println("main ends");
}
