//@ rule: warn.endless_recursion
//@ flags: --deny-warnings

const SKIP = false;

// Direct unconditional recursion.
fun spin(n: i64) -> i64 { //~ W0010
    return 1 + spin(n + 1);
}

// Mutual unconditional recursion (caller `call_ping` is NOT warned).
fun ping(n: i64) -> i64 { //~ W0010
    return pong(n + 1);
}
fun pong(n: i64) -> i64 { //~ W0010
    return ping(n + 1);
}
fun call_ping(n: i64) -> i64 {
    return ping(n);
}

// Calling itself inside `for { }` before any iteration can complete.
fun loop_self(n: i64) -> i64 { //~ W0010
    for {
        _ = loop_self(n + 1);
    }
}

// Branch with identical pure arguments.
fun same_arg(n: i64) -> i64 {
    if n == 0 {
        return same_arg(n); //~ W0010
    }
    return n;
}

// Branch after an earlier pure guard.
fun second_branch(n: i64) -> i64 {
    if n < 0 { return 0; }
    if n == 0 {
        return 1 + second_branch(n); //~ W0010
    }
    return n;
}

// Identical pure arguments in a match arm.
fun match_same(n: i64) -> i64 {
    return match n {
        0 => { yield match_same(n); }, //~ W0010
        _ => n,
    };
}

// Multiple pure parameters passed unchanged.
fun pair_same(a: i64, b: i64) -> i64 {
    if a < b {
        return pair_same(a, b); //~ W0010
    }
    return a;
}

fun main() {
    if SKIP {
        _ = spin(0);
        _ = call_ping(0);
        _ = loop_self(0);
    }
    println(same_arg(1) + second_branch(1) + match_same(1) + pair_same(2, 1));
}
