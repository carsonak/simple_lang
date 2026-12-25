//@ rule: enum.drop
// Every value of a variant is destroyed, not only the first.
struct Loud { n: i64; fun drop(self: *mut Self) { println(f"drop {self.n}"); } }
enum Held { None, One(Loud), Three(Loud, i64, Loud, Loud) }
fun main() {
    { const _held = Held.Three(Loud.{ n: 1 }, 7, Loud.{ n: 2 }, Loud.{ n: 3 }); println("three"); }
    { const _held = Held.One(Loud.{ n: 4 }); println("one"); }
    { const _held = Held.None; println("none"); }
}
