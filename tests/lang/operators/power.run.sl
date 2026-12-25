//@ rule: expr.power
//@ matrix: level=0,2
fun main() {
    const n = 3;
    println(f"{(-n) ** 2} {-(n ** 2)} {(-2) ** 2} {-(2 ** 2)}");
    println(f"{2.0 ** -1.0} {1 - n ** 2} {-n + 2 ** 3} {-n * 2} {2 ** 3 ** 2}");
}
