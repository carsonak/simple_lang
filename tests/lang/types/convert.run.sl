//@ rule: expr.convert
fun main() {
    const n: i64 = 300;
    const x: f64 = 1e30;
    println(f"{n as u8} {x as i32} {(0.0 / 0.0) as i32} {65 as char} {true as i64} {'a' as u32}");
    println(f"{n as bigint} {n as f64} {(n as bigint) as i8}");
}
