//@ rule: op.place
// What a `*mut` in a container leads to can be changed through a container that may change.
import std.collections;
type Row = collections.Vec![i64];
struct Point { x: i64; }
fun add(all: *mut collections.Vec![*mut Row]) {
    for i <- 0..all.len() {
        all[i].push(1);
        all[i].*.push(2);
        const row = all[i];
        row.push(3);
        row[0] = 7;
        grow(all[i]);
    }
}
fun grow(row: *mut Row) { row.push(4); }
fun count(all: *collections.Vec![*mut Row]) -> usize { return all[0].len() + all[1].len(); }
fun main() {
    var a = Row();
    var b = Row();
    {
        var all = collections.Vec![*mut Row]();
        all.push(a.&mut);
        all.push(b.&mut);
        add(all.&mut);
        println(count(all.&));
    }
    println(f"{a[..]} {b[..]}");
    var p = Point.{ x: 1 };
    {
        var points = collections.Vec![*mut Point]();
        points.push(p.&mut);
        points[0].x += 1;
        points[0].*.x += 1;
    }
    println(p.x);
}
