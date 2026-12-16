//@ rule: fun.capture
//@ rule: ref.closure
// Near twins of currying.run.sl and capture.lifetime.run.sl.
fun counter(start: i64) -> fun() -> i64 {
    var n = start;
    return fun[n.&mut]() -> i64 { n.* += 1; return n.*; }; //~ S0041
}

fun count_moved() -> fun() -> i64 {
    var n = 1;
    return fun[move n]() -> i64 { n += 1; return n; }; //~ S0005
}

fun greeting_view(greeting: String) -> fun() -> str {
    return fun[move greeting]() -> str { return greeting.as_str(); }; //~ S0041
}

fun greeting_given(greeting: String) -> fun() -> String {
    return fun[move greeting]() -> String { return greeting; }; //~ S0024
}

fun greeting_moved(greeting: String) -> fun() -> String {
    return fun[move greeting]() -> String { return move greeting; }; //~ S0024
}

fun view_of_local() -> fun() -> str {
    const text = String("local");
    const view = text.as_str();
    return fun[move view]() -> str { return view; }; //~ S0041
}

fun used_after_move() {
    const name = String("Ada");
    const greet = fun[move name]() { println(name.as_str()); };
    greet();
    println(name.as_str()); //~ S0012
}

fun changed_while_lent() {
    var n = 1;
    const look = fun[n.&]() -> i64 { return n.*; };
    println(f"{look()}");
    n = 2;
    println(f"{look()}"); //~ S0042
}

fun main() {}
