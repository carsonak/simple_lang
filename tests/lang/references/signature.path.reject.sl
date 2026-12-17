//@ rule: ref.signature
import std.collections;
import std.core;
struct Place { x: i64; names: collections.Vec![String]; }
struct Holder { place: *Place; }
struct Changer { place: *mut Place; }
struct Link { v: String; next: Option![*Link]; }
fun number(h: *Holder) -> *i64 { return h.place.x.&; }
fun name(h: *Holder) -> str { return h.place.names[0].as_str(); }
fun behind_mut(c: *Changer) -> *i64 { return c.place.x.&; }
fun last(n: *Link) -> *Link { var at = n; for { match at.next { Some(m) => { at = m; } None => { break; } } } return at; }
fun through_a_field() {
    var p = Place.{ x: 1, names: collections.Vec![String]() };
    const h = Holder.{ place: p.& };
    const r = number(h.&);
    const s = name(h.&);
    p.x = 5;
    println(r.*); //~ S0042
    println(s); //~ S0042
}
fun through_a_list() {
    var c = Link.{ v: String("c"), next: Option.None };
    const b = Link.{ v: String("b"), next: Option.Some(c.&) };
    const a = Link.{ v: String("a"), next: Option.Some(b.&) };
    const r = last(a.&);
    c.v = String("d");
    println(r.v); //~ S0042
}
fun through_a_mut() {
    var p = Place.{ x: 1, names: collections.Vec![String]() };
    var c = Changer.{ place: p.&mut };
    const r = behind_mut(c.&);
    c.place.x = 2;
    println(r.*); //~ S0042
}
fun main() {
    const cell = core.RefCell(5);
    const r = cell.borrow().*.&;
    println(r.*); //~ S0041
}
