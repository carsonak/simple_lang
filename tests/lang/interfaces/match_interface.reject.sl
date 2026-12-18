//@ rule: match.type
interface Shape { fun area(self: *Self) -> i64; }
struct Square { side: i64; fun area(self: *Self) -> i64 { return self.side * self.side; } }

fun changed(a: Any) -> i64 {
    return match a {
        _: *mut Shape => 1, //~ S0027
        _ => 0,
    };
}

fun not_any(q: Square) -> i64 {
    return match q {
        _: *Shape => 1, //~ S0027
        _ => 0,
    };
}

fun no_rest(a: Any) -> i64 {
    return match a { //~ S0033
        s: *Shape => s.area(),
    };
}

fun main() {}
