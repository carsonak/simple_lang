//@ rule: match.exhaustive
interface Shape { fun area(self: *Self) -> i64; }
struct Square { n: i64; fun area(self: *Self) -> i64 { return self.n; } }
enum Light { Red, Green }
fun a(x: Any) -> i64 { return match x { _: i64 => 1, _: i64 => 2, _ => 3 }; } //~ S0033
fun b(x: bool) -> i64 { return match x { true => 1, false => 2, _ => 3 }; } //~ S0033
fun c(x: Light) -> i64 { return match x { Red => 1, Green => 2, _ => 3 }; } //~ S0033
fun d(x: Union![i64, str]) -> i64 { return match x { _: i64 => 1, _: str => 2, _ => 3 }; } //~ S0033
fun e![T](x: T) -> i64 { return match x { _: i64 => 1, _: i64 => 2, _ => 3 }; } //~ S0033
fun f(x: Union![i64, str]) -> i64 { return match x { _: *Shape => 1, _ => 2 }; } //~ S0033
fun g(x: Union![i64, Square]) -> i64 {
    return match x { _: Square => 1, _: *Shape => 2, _ => 3 }; //~ S0033
}
fun main() { println(a(1) + b(true) + c(Light.Red) + d(1) + e(1) + f(1) + g(1)); }
