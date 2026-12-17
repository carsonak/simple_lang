//@ rule: ref.signature
import std.collections;
struct Place { x: i64; names: collections.Vec![String]; }
struct Holder { place: *Place; }
fun number(h: *Holder) -> *i64 { return h.place.x.&; }
fun main() {
    const p = Place.{ x: 1, names: collections.Vec![String]() };
    var r = p.x.&;
    {
        const h = Holder.{ place: p.& };
        r = number(h.&);
    }
    // It refers to `p`, not to `h`, which only led there.
    println(r.*);
}
