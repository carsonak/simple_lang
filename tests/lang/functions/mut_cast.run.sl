//@ rule: unsafe.raw
@[unsafe]
fun write_through(p: *mut i64) {
    const r = p as *i64;
    const same = p as *mut i64;
    const raw = p as RawPtr;
    const again = raw as *mut i64;
    again.* = r.* + 1;
    same.* += 1;
}
fun main() {
    var n = 1;
    write_through(n.&mut);
    println(n);
}
