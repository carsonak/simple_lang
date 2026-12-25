//@ rule: expr.convert
fun main() {
    var a = u512.max();
    var b = i512.min();
    var c = u129.max();
    var d: u200 = 340282346638528859811704183484516925440;
    var e: i256 = -16777217;
    var f: u256 = (1 as u256) << 127;
    var g: u200 = 340282356779733661637539395458142568448;
    println(f"{a as f32} {b as f32} {c as f32} {d as f32} {e as f32} {f as f32} {g as f32}");
    println(f"{a as f64} {e as f64} {0 as u200 as f32}");
}
