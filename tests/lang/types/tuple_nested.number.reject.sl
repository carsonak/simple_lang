//@ rule: type.tuple
fun main() {
    const t = ((1, 2), 3);
    const c = t.0.1e1; //~ P0001
}
