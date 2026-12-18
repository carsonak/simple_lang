//@ rule: ref.outlive
// A temporary made for a `yield` ends with it, before the block's value is used.
fun main() {
    const pick = false;
    const s = f"made {if pick { yield "a"; } else { yield f"b {1}" as str; }}";  //~ S0041
    println(s);
}
