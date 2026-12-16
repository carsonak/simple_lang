//@ rule: struct.packed
import std.json;
packed struct H { a: u8; b: u32; c: u8; }
struct N { a: u8; b: u32; c: u8; }
packed struct Bits { low: u3; mid: i5; high: u4; top: u4; }
packed struct Odd { on: bool; n: i12; }
packed struct Outer { tag: u3; bits: Bits; ratio: f32; on: bool; }
packed struct Pair![T] { a: T; b: T; }
struct Holder { first: u8; bits: Bits; }
fun bump(b: *mut Bits) { b.mid -= 1; b.top = 9; }
/// Writes and reads back every value of a 16-bit struct.
fun all_values() -> i64 {
    var wrong = 0;
    for i <- 0..65536 {
        const n = i as u16;
        const b = Bits.{ low: n as u3, mid: (n >> 3) as i5, high: (n >> 8) as u4, top: (n >> 12) as u4 };
        var c: Bits;
        c.top = b.top;
        c.low = b.low;
        c.high = b.high;
        c.mid = b.mid;
        const back = n as Bits;
        if b as u16 != n or c as u16 != n or back.mid != b.mid or back.top != b.top { wrong += 1; }
    }
    return wrong;
}
fun main() {
    const h = H.{ a: 1, b: 4294967295, c: 3 };
    println(f"{size_of![H]()} {size_of![N]()} {h.a} {h.b} {h.c}");
    println(f"{size_of![Bits]()} {size_of![Odd]()} {size_of![Outer]()} {size_of![[3]Odd]()} {size_of![Pair![u3]]()}");
    println(f"{all_values()}");
    var o = Outer.{ tag: 5, bits: Bits.{ low: 7, mid: -16, high: 1, top: 2 }, ratio: -1.5, on: true };
    o.bits.mid += 3;
    o.bits.high = 15;
    o.ratio = o.ratio * 2.0;
    println(f"{o}");
    var many = [Holder.{ first: 255, bits: 0 as u16 as Bits }; 2];
    bump(many[1].bits.&mut);
    many[1].bits.low = 1;
    println(f"{many[0].bits as u16} {many[1].bits} {many[1].first}");
    const odd = Odd.{ on: true, n: -2048 };
    println(f"{odd.on} {odd.n} {odd as u13}");
    println(json.encode(o.bits).unwrap_or(String("?")).as_str());
}
