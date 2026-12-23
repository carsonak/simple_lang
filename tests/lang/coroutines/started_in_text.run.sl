//@ rule: coro.spawn
//@ timeout: 10
//@ matrix: workers=1,4
// The only task of this program is started inside interpolated text. Dropping it has to end its
// loop, which only works when the compiler has noticed that the program has tasks.
fun count_forever(running: Chan![bool]) -> i64 {
    running <- true;
    var turns = 0;
    for { turns = turns.wrapping_add(1); }
    return turns;
}

fun forget(_: Task![i64], running: Chan![bool]) -> str {
    _ = <-running;
    return "cancelled";
}

fun main() {
    const running = Chan![bool]();
    println(f"{forget(cor count_forever(running.dup()), running)}");
}
