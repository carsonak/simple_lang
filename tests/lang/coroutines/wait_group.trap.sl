//@ rule: coroutine.lock
//@ trap: RT0024
import std.sync;
fun main() {
    const group = sync.WaitGroup();
    group.add(1);
    group.done();
    group.done();
}
