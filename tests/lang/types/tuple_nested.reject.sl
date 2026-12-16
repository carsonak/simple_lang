//@ rule: type.tuple
fun main() {
    const t = ((1, 2), 3);
    const a = t.0.2;    //~ S0030
    const b = t.1.0;    //~ S0030
}
