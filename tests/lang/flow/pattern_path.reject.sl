//@ rule: match.pattern
//@ rule: match.type
enum Light { Red, Green }
enum Fruit { Red, Green }
enum Pair { Both(i64, str), Neither }
fun a(x: Light) -> i64 { return match x { Fruit.Red => 1, _ => 2 }; } //~ S0027
fun b(x: Light) -> i64 { return match x { No.Such.Green => 1, _ => 2 }; } //~ S0027
fun c(x: Pair) -> i64 { return match x { Whatever.Both => 0, Neither => 0, _ => 1 }; } //~ S0027
fun d(x: Option![i64]) -> i64 { return match x { Result.Some(_) => 0, _ => 1 }; } //~ S0027
fun main() { println(f"{a(Light.Red)} {b(Light.Red)} {c(Pair.Neither)} {d(Option.None)}"); }
