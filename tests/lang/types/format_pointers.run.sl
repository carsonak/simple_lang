//@ rule: format.pointer
//@ matrix: level=0,2
import std.collections;
import std.core;
import std.sync;

struct Point { x: i64; y: i64; }
struct Line { from: *Point; to: *Point; }
/// A list, which may be a ring.
struct Node { v: i64; next: core.Cell![Option![*Node]]; }
/// The same with owners.
struct Shared { v: i64; next: core.RefCell![Option![core.Rc![Shared]]]; }
/// A tree has no way back.
struct Tree { v: i64; left: Option![core.Owned![Tree]]; rest: collections.Vec![Tree]; }
interface Named { fun name(self: *Self) -> str; }
fits Named for Point { fun name(self: *Self) -> str { return "point"; } }

/// Where there is an address, only its first characters are the same in each run.
fun hides(text: str) -> bool { return starts_with(text, "0x"); }

fun starts_with(text: str, start: str) -> bool {
    return text.len() >= start.len() and text[0..start.len()] == start;
}

fun ends_with(text: str, end: str) -> bool {
    return text.len() >= end.len() and text[text.len() - end.len()..] == end;
}

fun main() {
    const a = Point.{ x: 1, y: 2 };
    const b = Point.{ x: 3, y: 4 };
    println(a.&);
    println(Line.{ from: a.&, to: b.& });
    const text = "t";
    println(f"{text.&} {[text.&]} {(a.&).&}");
    println(f"{a.&:r}");
    println(collections.Vec.from([a.&, b.&]));
    println(f"{core.Rc("a")} {[core.Rc("a")]} {core.Owned(a.&)} {sync.Arc(core.Rc(5))}");
    println(sync.Mutex(7).lock());

    // The address, and what is there.
    const shown = f"{a.&:p}";
    println(f"{hides(shown[..])} {ends_with(shown[..], " -> Point.{ x: 1, y: 2 }")}");
    const owner = f"{core.Rc("a"):p}";
    println(f"{hides(owner[..])} {ends_with(owner[..], " -> \"a\"")}");

    // A ring ends where it could begin again.
    const first = Node.{ v: 1, next: core.Cell(Option![*Node].None) };
    const second = Node.{ v: 2, next: core.Cell(Option![*Node].Some(first.&)) };
    first.next.set(Option![*Node].Some(second.&));
    const ring = f"{first.&}";
    println(starts_with(ring[..], "Node.{ v: 1, next: Cell(Option.Some(0x"));
    const owned = core.Rc(Shared.{ v: 1, next: core.RefCell(Option![core.Rc![Shared]].None) });
    owned.next.borrow_mut().* = Option![core.Rc![Shared]].Some(owned.dup());
    println(starts_with(f"{owned}"[..], "Shared.{ v: 1, next: RefCell(Option.Some(0x"));
    println(starts_with(f"{owned:r}"[..], "core.Rc![Shared](Shared.{ v: 1, next: core.RefCell"));
    owned.next.borrow_mut().* = Option![core.Rc![Shared]].None;

    // A tree prints to its leaves.
    const leaf = Tree.{ v: 2, left: Option![core.Owned![Tree]].None, rest: collections.Vec![Tree]() };
    const root = Tree.{ v: 1, left: Option![core.Owned![Tree]].Some(core.Owned(move leaf)),
                        rest: collections.Vec![Tree]() };
    println(f"{root} {[root.&].len()}");
    println(hides(f"{a.& as *Named}"[..]));
}
