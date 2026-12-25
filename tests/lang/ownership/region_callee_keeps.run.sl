//@ rule: region.move_out
// A function may keep an argument in any place that its other arguments lead to, however indirectly.
// The argument then leaves the region.
import std.collections;
import std.core;
import std.sync;
type Texts = collections.Vec![String];
struct Out { list: *mut Texts; }
struct Shelf { list: *core.RefCell![Texts]; fun keep(self: *Self, value: String) { self.list.borrow_mut().push(move value); } }
interface Keeper { fun keep(self: *Self, value: String); }
fun through_field(out: Out, value: String) { out.list.push(move value); }
fun through_inner(out: *mut Out, value: String) { out.list.push(move value); }
fun through_cell(list: *core.RefCell![Texts], value: String) { list.borrow_mut().push(move value); }
fun through_lock(list: *sync.Mutex![Texts], value: String) { list.lock().push(move value); }
fun through_interface(shelf: *Keeper, value: String) { shelf.keep(move value); }
fun directly(list: *mut Texts, value: String) { list.push(move value); }
fun hand_over(value: String, take: fun(String) -> ()) { take(move value); }
fun main() {
    var kept = Texts();
    const cell = core.RefCell(Texts());
    const locked = sync.Mutex(Texts());
    const shelf = Shelf.{ list: cell.& };
    region r {
        const n = 42;
        directly(kept.&mut, f"directly, with a text that needs memory {n}");
        through_field(Out.{ list: kept.&mut }, f"by a field, with a text that needs memory {n}");
        {
            var out = Out.{ list: kept.&mut };
            through_inner(out.&mut, f"by a field of a place, a text that needs memory {n}");
        }
        through_cell(cell.&, f"in a cell, with a text that needs memory {n}");
        shelf.keep(f"by a method, with a text that needs memory {n}");
        through_interface(shelf.& as *Keeper, f"by an interface, with a text that needs memory {n}");
        through_lock(locked.&, f"under a lock, with a text that needs memory {n}");
        const keep = fun[cell.&](value: String) { cell.borrow_mut().push(move value); };
        keep(f"by a closure, with a text that needs memory {n}");
        hand_over(f"by a closure as an argument, with a text that needs memory {n}",
            fun[kept.&mut](value: String) { kept.push(move value); });
    }
    for text <- kept[..] { println(text); }
    for text <- cell.borrow()[..] { println(text); }
    println(locked.lock()[0]);
}
