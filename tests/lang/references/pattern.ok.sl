//@ rule: ref.pattern
fun at(o: *Option![String]) -> str { return match o.* { Option.Some(s) => s.as_str(), Option.None => "none" }; }
fun main() {
    var o = Option![String].Some(String("held"));
    println(at(o.&));
    match o { Option.Some(s) => { println(s.as_str()); o = Option.None; }, Option.None => { } }
    var n = Option![i64].Some(3);
    // A number is copied out of the value.
    match n { Option.Some(x) => { n = Option.None; println(f"{x}"); }, Option.None => { } }
    var a = [String("x"), String("y")];
    for s <- a { println(s.as_str()); a[0] = String("z"); break; }
}
