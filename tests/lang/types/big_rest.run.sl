//@ rule: big.parts
//@ matrix: level=0,2
fun rest![T: Numeric](a: T, b: T) -> T { return a % b; }

fun main() {
    const a = bigrat.from_i64(7, 2);
    const b = bigrat.from_i64(2, 3);
    println(f"{a % b} {-a % b} {a % -b} {rest(a, a)}");
    // The quotient is cut to a whole number, so this gives `a` again.
    println(a % b + b * 5 == a);
    const x: bigfloat = 7.5;
    const y: bigfloat = 2.0;
    println(f"{x % y:.3} {-x % y:.3} {rest(x, y):.3} {rest(7.5, 2.0)} {rest(-7, 2)}");
}
