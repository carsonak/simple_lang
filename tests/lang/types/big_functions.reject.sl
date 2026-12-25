//@ rule: big.parts
fun main() {
    const x = bigfloat.from_i64(8, 30);
    println(f"{x.log()}"); //~ S0016
    println(f"{x.ln(x)}"); //~ S0016
    println(f"{x.log("2")}"); //~ S0010
}
