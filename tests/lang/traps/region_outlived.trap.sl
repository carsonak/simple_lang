//@ rule: trap.region
//@ trap: RT0002
import std.collections;
fun main() {
    var late: fun() -> () = fun() {};
    region {
        var inner = collections.Vec![i64]();
        inner.push(1);
        late = fun[move inner]() { inner.push(2); };
    }
    late();
}
