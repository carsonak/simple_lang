//@ rule: match.generic
interface Shape { fun area(self: *Self) -> i64; }
struct Square { side: i64; fun area(self: *Self) -> i64 { return self.side * self.side; } }
struct Plain { n: i64; }

fun describe![T](x: *T) -> i64 {
    return match x {
        s: *Shape => s.area(),
        _ => -1,
    };
}

fun kind![T](x: T) -> str {
    return match x {
        _: i64 => "number",
        _: str => "text",
        _ => "other",
    };
}

fun width![T](x: T) -> i64 {
    match x {
        n: i64 => { return n * 2; }
        _ => { return 0; }
    }
}

fun shape_or_not![T](x: *T) -> bool {
    return x fits Shape;
}

fun main() {
    const sq = Square.{ side: 4 };
    const pl = Plain.{ n: 1 };
    println(f"{describe(sq.&)} {describe(pl.&)}");
    const t = kind("a");
    println(f"{kind(5)} {t} {kind(2.5)}");
    println(f"{width(21)} {width(true)}");
    println(f"{shape_or_not(sq.&)} {shape_or_not(pl.&)}");
}
