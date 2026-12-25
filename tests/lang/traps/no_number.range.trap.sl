//@ rule: trap.number
//@ trap: RT0006
// Without a limit the exponent would wrap around, and the number would be below 1.
fun main() {
    var x = bigfloat.from_i64(2, 64);
    for _ <- 0..70 { x = x * x; }
    println(f"{x > 1 as bigfloat}");
}
