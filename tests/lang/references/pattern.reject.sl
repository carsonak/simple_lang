//@ rule: ref.pattern
fun at(o: *Option![i64]) -> *i64 {
    match o.* { Option.Some(x) => { return x.&; }, Option.None => { } } //~ S0041
    return at(o);
}
fun item(xs: []i64) -> *i64 { for x <- xs { return x.&; } return item(xs); } //~ S0041
fun main() {
    var o = Option![String].Some(String("held"));
    match o { Option.Some(s) => { o = Option.None; println(s.as_str()); }, Option.None => { } } //~ S0042
    var a = [String("x"), String("y")];
    for s <- a { a[0] = String("z"); println(s.as_str()); } //~ S0042
}
