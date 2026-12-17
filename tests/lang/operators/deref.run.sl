//@ rule: op.deref
import std.collections;
import std.core;
import std.sync;
struct Node { value: i64; next: Option![core.Owned![Node]]; fun twice(self: *Self) -> i64 { return self.value * 2; } fun add(self: *mut Self, n: i64) { self.value += n; } }
struct Box {
    inner: Node;
    raw: i64;
    op deref(self: *Self) -> *Node { println("read"); return self.inner.&; }
    op deref_mut(self: *mut Self) -> *mut Node { println("write"); return self.inner.&mut; }
    fun get(self: *Self) -> i64 { return self.raw; }
}
struct Hidden { raw: i64; }
fun show(o: *core.Owned![Node]) -> i64 { return o.value + o.twice(); }
fun main() {
    var o = core.Owned(Node.{ value: 1, next: Option.None });
    o.value = 5;
    o.add(2);
    o.*.value += 1;
    println(f"{o.value} {o.twice()} {show(o.&)}");
    o.next = Option.Some(core.Owned(Node.{ value: 9, next: Option.None }));
    match o.next { Some(n) => { println(n.value); }, None => {}, }

    var b = Box.{ inner: Node.{ value: 1, next: Option.None }, raw: 3 };
    b.value = 4;
    b.add(b.raw);
    println(f"{b.value} {b.get()}");

    // Its own field `raw` is private, so this one is meant.
    const h = core.Rc(Hidden.{ raw: 6 });
    println(h.raw);
    const r = core.Rc(String("shared"));
    println(f"{r.len()} {r.*} {r == core.Rc(String("shared"))} {core.Owned(1) < core.Owned(2)}");
    const cell = core.RefCell(collections.Vec![i64]());
    cell.borrow_mut().push(7);
    cell.borrow_mut()[0] += 1;
    println(f"{cell.borrow().len()} {cell.borrow()[0]}");

    const m = sync.Mutex(10);
    { var g = m.lock(); g.* += 1; }
    println(m.lock().*);

    var seen = collections.HashSet![core.Owned![i64]]();
    _ = seen.insert(core.Owned(4));
    println(seen.contains(core.Owned(4).&));
}
