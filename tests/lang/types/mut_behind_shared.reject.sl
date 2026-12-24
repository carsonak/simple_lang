//@ rule: type.immutable
// A `*mut` that is reached through a `*T` or a `[]T` only allows reading, however far it is away.
import std.collections;
struct Editor { lines: *mut collections.Vec![i64]; count: *mut i64; items: []mut i64; }
struct Desk { editor: Editor; }

fun by_method(e: *Editor) { e.lines.push(1); }   //~ S0005
fun by_operator(e: *Editor) { e.count.* += 1; }  //~ S0005
fun by_element(e: *Editor) { e.items[0] = 1; }   //~ S0005
fun by_slice(e: *Editor) { set(e.items[0..1]); } //~ S0010
fun deeper(d: *Desk) { d.editor.count.* = 1; }   //~ S0005
fun two_pointers(p: **mut i64) { p.*.* = 5; }    //~ S0005
fun slice(xs: []*mut i64) { xs[0].* = 9; }       //~ S0005

// Neither does a copy of it lead around that.
fun by_copy(e: *Editor) { const p = e.count; p.* = 1; }       //~ S0005
fun by_argument(e: *Editor) { increase(e.count); }            //~ S0005
fun by_result(e: *Editor) -> *mut i64 { return e.count; }     //~ S0005
fun whole(d: *Desk) { const e = d.editor; e.count.* = 1; }    //~ S0005
fun by_loop(xs: []*mut i64) { for x <- xs { x.* = 1; } }      //~ S0005
fun loop_copy(xs: []*mut i64) { for x <- xs { increase(x); } } //~ S0005
fun by_pattern(o: *Option![*mut i64]) {
    if const Option.Some(p) = o.* { p.* = 1; } //~ S0005
    match o.* { Option.Some(p) => increase(p), Option.None => {} } //~ S0005
}
fun by_items(v: *collections.Vec![*mut i64]) { for x <- v { x.* = 1; } } //~ S0005

fun increase(n: *mut i64) { n.* += 1; }
fun set(xs: []mut i64) { xs[0] = 1; }

interface Grows { fun grow(self: *Self); }
struct Growing { v: *mut collections.Vec![i64]; fun grow(self: *Self) { self.v.push(1); } } //~ S0005
