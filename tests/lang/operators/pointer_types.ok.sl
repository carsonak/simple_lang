//@ rule: type.mismatch
struct A { n: i64; }
fun main() {
    var a = A.{ n: 1 };
    const b = A.{ n: 1 };
    const p = a.&;
    println(f"{p == a.&} {p == b.&} {p != b.&}");
}
