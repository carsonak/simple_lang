//@ rule: match.type
interface Shape { fun area(self: *Self) -> i64; }
struct Square { side: i64; fun area(self: *Self) -> i64 { return self.side * self.side; } }
struct Circle { r: i64; }
fits Shape for Circle { fun area(self: *Self) -> i64 { return 3 * self.r * self.r; } }
struct Note { text: String; }

fun describe(a: Any) -> i64 {
    return match a {
        n: i64 => n,
        s: *Shape => s.area(),
        _ => -1,
    };
}

fun pick(u: Union![Square, Note, i64]) -> i64 {
    return match u {
        s: *Shape => s.area(),
        n: Note => n.text.len() as i64,
        i: i64 => i,
    };
}

fun first_area(a: Any) -> i64 {
    if const s: *Shape = a {
        return s.area();
    }
    return 0;
}

fun main() {
    println(f"{describe(5 as Any)} {describe(Square.{ side: 3 } as Any)}");
    const word = "x" as Any;
    println(f"{describe(Circle.{ r: 2 } as Any)} {describe(word)}");
    const abc = Note.{ text: String("abc") };
    const pn = pick(move abc);
    println(f"{pick(Square.{ side: 4 })} {pn} {pick(7)}");
    println(f"{first_area(Circle.{ r: 1 } as Any)} {first_area(1.5 as Any)}");
}
