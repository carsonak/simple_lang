//@ rule: type.mismatch
fun main() {
    const a = 1;
    const b = "x";
    println(a.& == b.&); //~ S0028
}
