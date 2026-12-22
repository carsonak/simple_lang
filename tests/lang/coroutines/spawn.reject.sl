//@ rule: coroutine.spawn
fun main() {
    const x = 1;
    _ = cor x; //~ S0013
}
