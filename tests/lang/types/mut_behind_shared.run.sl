//@ rule: type.immutable
// What the accepted twins of mut_behind_shared.reject.sl do: a `*mut` allows changes when it is
// reached through values and `*mut`, also where a `const` holds it, and reading in any case.
import std.collections;
struct Editor { lines: *mut collections.Vec![i64]; count: *mut i64; items: []mut i64; }
struct Desk { editor: Editor; }

fun change(e: *mut Editor) {
    e.lines.push(1);
    e.count.* += 1;
    e.items[0] = 1;
    set(e.items[1..2]);
    increase(e.count);
}
fun deeper(d: *mut Desk) { change(d.editor.&mut); }
fun two_pointers(p: *mut *mut i64) { p.*.* += 5; }
fun slice(xs: []mut *mut i64) { xs[0].* += 9; for x <- xs { increase(x); x.* += 1; } }
fun by_pattern(o: *mut Option![*mut i64]) { if const Option.Some(p) = o.* { p.* += 1; increase(p); } }
fun read(e: *Editor) -> i64 {
    var sum = e.lines.len() as i64 + e.count.* + e.items[0] + total(e.items[..]);
    for x <- e.lines { sum += x; }
    sum += look(e.count as *i64);
    return sum;
}
fun by_items(v: *collections.Vec![*mut i64]) -> i64 { var sum = 0; for x <- v { sum += x.*; } return sum; }
fun optional(o: *Option![*mut i64]) -> i64 { return match o.* { Option.Some(p) => p.*, Option.None => 0 }; }

fun look(n: *i64) -> i64 { return n.*; }
fun total(xs: []i64) -> i64 { var sum = 0; for x <- xs { sum += x; } return sum; }
fun increase(n: *mut i64) { n.* += 1; }
fun set(xs: []mut i64) { xs[0] = 1; }

fun main() {
    var lines = collections.Vec![i64]();
    var count = 0;
    var items = [0, 0, 0];
    {
        const e = Editor.{ lines: lines.&mut, count: count.&mut, items: items[..] };
        // The constant holds pointers; what they lead to may change.
        e.lines.push(4);
        e.count.* += 1;
        increase(e.count);
        println(read(e.&));
        var desk = Desk.{ editor: e };
        deeper(desk.&mut);
        println(read(desk.editor.&));
    }
    println(f"{lines.len()} {count} {items}");
    {
        var p = count.&mut;
        two_pointers(p.&mut);
    }
    { var all = [count.&mut]; slice(all[..]); }
    { var o = Option![*mut i64].Some(count.&mut); by_pattern(o.&mut); println(optional(o.&)); }
    { var v = collections.Vec![*mut i64](); v.push(count.&mut); println(by_items(v.&)); }
}
