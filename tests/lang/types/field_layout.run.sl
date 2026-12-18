//@ rule: type.field_order
// Whatever order the fields are stored in, a program sees them as written:
// printing, comparing, copying, changing a field, and destroying.
struct Loud { name: str; fun drop(self: *mut Self) { println(f"drop {self.name}"); } }

@[derive(Ord)]
struct Mixed { a: u8; b: i64; c: u8; d: i64; }

struct Owner { first: Loud; small: u8; second: Loud; big: i64; }

fun main() {
    const m = Mixed.{ a: 1, b: 2, c: 3, d: 4 };
    var n = m;
    n.c = 9;
    println(f"{m} {n}");
    println(f"{m == n} {m < n} {n.c} {m.b + n.d}");
    {
        const o = Owner.{ first: Loud.{ name: "first" }, small: 1,
                          second: Loud.{ name: "second" }, big: 2 };
        println(f"{o.small + 1} {o.big}");
    }
}
