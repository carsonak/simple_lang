//@ rule: trap.region
//@ trap: RT0002
import std.collections;
// Without moving it: only '@[unsafe]' code can leave a container behind.
@[unsafe]
fun copy_bytes(from: *collections.Vec![i64], to: *mut collections.Vec![i64]) {
    ptr_write![collections.Vec![i64]](to as RawPtr, ptr_read![collections.Vec![i64]](from as RawPtr));
}
fun main() {
    var outer = collections.Vec![i64]();
    region {
        var inner = collections.Vec![i64]();
        inner.push(1);
        copy_bytes(inner.&, outer.&mut);
    }
    outer.push(2);
}
