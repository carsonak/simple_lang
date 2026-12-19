//@ rule: match.generic
interface Shape { fun area(self: *Self) -> i64; }

fun no_rest![T](x: T) -> i64 {
    return match x { //~ S0033
        _: i64 => 1,
    };
}

fun mutable![T](x: *mut T) -> i64 {
    return match x {
        s: *mut Shape => 1, //~ S0027
        _ => 0,
    };
}

fun literal![T](x: T) -> i64 {
    return match x {
        _: i64 => 1,
        5 => 2, //~ S0027
        _ => 0,
    };
}

fun wrong_use![T](x: T) -> bool {
    return match x {
        n: i64 => n, //~ S0010
        _ => false,
    };
}

fun after_rest![T](x: T) -> i64 {
    return match x {
        _ => 0,
        _: i64 => 1, //~ S0033
    };
}

fun main() {}
