//@ rule: function.c_names
// Functions may be called like those of C, which the runtime uses itself.
fun pow(a: f64, b: f64) -> f64 { return 1.0; }
fun malloc(n: i64) -> i64 { return n; }
fun free(n: i64) -> i64 { return n; }
fun memcpy() -> i64 { return 3; }
fun main() {
    println(f"{2.0 ** 3.0} {pow(2.0, 3.0)} {malloc(1)} {free(2)} {memcpy()}");
}
