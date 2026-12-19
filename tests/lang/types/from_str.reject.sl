//@ rule: type.from_str
import std.core;
struct Pt { x: i64; }
fun no_bound![T](text: str) -> i64 {
    _ = T.from_str(text);           //~ S0030
    return 0;
}
fun read![T: core.FromStr](text: str) -> Result![T, core.ParseError] {
    return T.from_str(text, 10);    //~ S0016
}
fun main() {
    _ = i64.from_str();             //~ S0016
    _ = i64.from_str("1", "2");     //~ S0016
    _ = i200.from_str("1");         //~ S0030
    _ = read![Pt]("1");             //~ S0008
    _ = "12".to_i64();              //~ S0030
}
