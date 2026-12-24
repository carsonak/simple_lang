//@ rule: match.exhaustive
// What is needless in one instance of a generic function is not in another.
enum Light { Red, Green }
fun same![T, U](x: T) -> i64 { return match x { _: T => 1, _: U => 2, _ => 3 }; }
fun a(x: Light) -> i64 { return match x { Red => 1, _ => 2 }; }
fun main() { println(f"{same![i64, i64](1)} {same![i64, str](1)} {a(Light.Green)}"); }
