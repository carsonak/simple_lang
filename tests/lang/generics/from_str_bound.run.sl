//@ rule: type.from_str
// A type of the program fits FromStr with its own function, and generic code
// reads any type that fits through 'T.from_str'.
import std.collections;
import std.core;
struct Pt {
    x: i64;
    y: i64;
    fun from_str(text: str) -> Result![Self, core.ParseError] {
        const b = text as []u8;
        var at: usize = 0;
        for at < b.len() and b[at] != 44 {
            at += 1;
        }
        if at == b.len() {
            return Result.Err(core.ParseError.InvalidDigit);
        }
        const x = i64.from_str(text[0..at])?;
        const y = i64.from_str(text[at + 1..b.len()])?;
        return Result.Ok(Pt.{ x: x, y: y });
    }
}
fun read_all![T: core.FromStr](texts: []str) -> collections.Vec![T] {
    var out = collections.Vec![T]();
    for t <- texts {
        match T.from_str(t) {
            Result.Ok(v) => out.push(move v),
            Result.Err(_) => {},
        }
    }
    return out;
}
fun main() {
    const pts = read_all![Pt](["1,2", "x", "3,-4"][..]);
    for p <- pts[..] {
        println(f"{p.x} {p.y}");
    }
    const ns = read_all![u8](["7", "300", "9"][..]);
    println(ns.len());
    const fs = read_all![f64](["0.5", "?"][..]);
    println(fs.len());
}
