//@ rule: coroutine.same_result
//@ matrix: level=0,3 workers=1,4
// A function that waits and gives back a `()` that it has in a variable: the caller has no
// place for a result.
fun give_back![T](value: T) -> T { yield; const kept = move value; yield; return kept; }
fun nothing() {}
fun of_task() -> () { const ended = wait cor nothing(); return ended; }
fun main() {
    give_back(());
    wait cor give_back(());
    of_task();
    wait cor of_task();
    println(give_back(7) + wait cor give_back(8));
}
