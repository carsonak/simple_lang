//@ rule: coroutine.value
//@ trap: RT0023
import std.sync;
fun main() {
    const lock = sync.RwLock(1);
    const first = lock.write();
    const second = lock.read();
    println(first.* + second.*);
}
