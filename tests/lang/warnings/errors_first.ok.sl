//@ rule: warn.after_errors
fun main() {
    const _unused = 1;
    const x: i64 = 2;
    println(x);
}
