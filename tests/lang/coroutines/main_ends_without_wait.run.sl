//@ rule: coroutine.main_ends
//@ timeout: 10
//@ matrix: workers=1,2,4,64 monitor=on,off

fun forever() { for { yield; } }

/// `main` never waits. The detached task may or may not have started, and does
/// not keep the program from ending.
fun main() {
    cor forever();
    println("main ends");
}
