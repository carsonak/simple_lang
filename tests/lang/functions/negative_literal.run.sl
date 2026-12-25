//@ rule: type.mismatch
fun larger![T: Ord](a: T, b: T) -> T { if a > b { return a; } return b; }
fun product![T: Numeric](a: T, b: T) -> T { return a * b; }
fun main() {
    var x: i32 = -5;
    println(f"{larger(x, -1)} {larger(-7, x)} {product(-1.5, 2.0)} {larger(-2, -3)}");
}
