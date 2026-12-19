//@ rule: big.parts
fun main() {
    const n = 12 as bigint;
    _ = n.num();     //~ S0030
    const r = bigrat.from_i64(1, 2);
    _ = r.bit_len(); //~ S0030
}
