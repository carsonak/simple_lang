//@ rule: ref.cell
import std.core;
import std.sync;
import std.collections as col;
struct Node { value: i64; next: core.Cell![Option![*Node]]; }
fun link(from: *Node, to: *Node) { from.next.set(Option.Some(to)); }
fun main() {
    const c = core.Cell("none");
    const r = core.RefCell(col.Vec![str]());
    const m = sync.Mutex("none");
    const n = Node.{ value: 1, next: core.Cell(Option![*Node].None) };
    {
        const s = f"inner{1}";
        const other = Node.{ value: 2, next: core.Cell(Option![*Node].None) };
        c.set(s.as_str());
        r.borrow_mut().get_mut().push(s.as_str());
        m.lock().set(s.as_str());
        link(n.&, other.&);
    }
    println(c.get()); //~ S0041
    println(r.borrow().get().as_slice()[0]); //~ S0041
    println(m.lock().get().*); //~ S0041
    println(f"{n.next.get().is_some()}"); //~ S0041
}
