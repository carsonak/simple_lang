//@ rule: coroutine.main
//@ timeout: 20
//@ matrix: workers=1,2,4 monitor=on,off

// `main` itself has no word for waiting here. It waits in what it calls.
fun answer(n: i64) -> i64 { yield; return n; }
fun ask(n: i64) -> i64 { return wait cor answer(n); }

interface Asks { fun ask(self: *Self) -> i64; }
struct Asker { n: i64; fun ask(self: *Self) -> i64 { return wait cor answer(self.n); } }
fun ask_any(who: *Asks) -> i64 { return who.ask(); }

struct Goodbye {
    fun drop(self: *mut Self) { println(wait cor answer(4)); }
}

fun main() {
    println(ask(1));
    const asker = Asker.{ n: 2 };
    println(ask_any(asker.& as *Asks));
    const closure = fun(n: i64) -> i64 { return wait cor answer(n); };
    println(closure(3));
    { const _goodbye = Goodbye.{}; }
    const _dropped = cor answer(5); // cancelled and waited for at the end of `main`
    println("end");
}
