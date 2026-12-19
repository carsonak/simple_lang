//@ rule: big.parts
fun main() {
    const r = bigrat.from_i64(-6, 4);
    println(f"{r.num()} {r.den()}");
    more();
    println(f"{(0 as bigint).bit_len()} {(1 as bigint).bit_len()} {(-(1 as bigint) << 100).bit_len()}");
}
fun more() {
    const f = bigfloat.from_bigint(10 as bigint, 30) / bigfloat.from_i64(4, 30);
    println(f"{f:.3f}");
}
