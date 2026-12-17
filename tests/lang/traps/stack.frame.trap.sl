//@ rule: trap.stack
//@ trap: RT0017
// A frame that is larger than the guard pages below the stack.
@[noinline]
fun touch(a: []mut i64) { a[3] = 1; }
fun main() {
    var large: [8000000]i64;
    touch(large[..]);
    println(f"{large[3]}");
}
