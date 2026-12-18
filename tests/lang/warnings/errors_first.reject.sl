//@ rule: warn.after_errors
fun main() {
    const unused = 1;
    const x: i64 = "text"; //~ S0010
}
