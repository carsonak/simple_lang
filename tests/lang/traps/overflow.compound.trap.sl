//@ rule: trap.overflow
//@ trap: RT0016
fun main() {
    var total: i8 = 1;
    for _ <- 0..10 { total *= 3; }
    println(f"{total}");
}
