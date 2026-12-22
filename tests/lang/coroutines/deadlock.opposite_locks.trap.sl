//@ rule: coroutine.deadlock
//@ trap: RT0026
//@ matrix: workers=1,2,4 monitor=on,off
import std.sync;
import std.time;
fun lock_both(a: *sync.Mutex![i64], b: *sync.Mutex![i64]) {
    var first = a.lock();
    time.sleep(time.millis(5)); // so that both have one
    var second = b.lock();
    first.* += 1; second.* += 1;
}
fun tick() { for { time.sleep(time.millis(1)); } }
fun main() {
    const a = sync.Mutex(0); const b = sync.Mutex(0);
    cor tick(); // the rest of the program goes on
    const one = cor lock_both(a.&, b.&);
    const two = cor lock_both(b.&, a.&);
    wait one; wait two;
}
