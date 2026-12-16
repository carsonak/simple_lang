//@ rule: trap.number
fun whole(x: f64) -> bigint { return x as bigint; }
fun main() { println(f"{whole(2.5)} {bigfloat.from_i64(4, 64).sqrt()}"); }
