//@ rule: coroutine.fair
//@ timeout: 10
//@ matrix: workers=1,2,4,64 monitor=on,off
//@ matrix: workers=1 seed=1,2,3
import std.sync;

fun work(group: *sync.WaitGroup) { yield; group.done(); }

/// While `main` waits for the group, somebody has to run the only task.
fun main() {
    const group = sync.WaitGroup();
    group.add(1);
    const t = cor work(group.&);
    group.wait_all();
    wait t;
    println("done");
}
