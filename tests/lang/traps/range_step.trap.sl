//@ rule: flow.range_step
//@ trap: RT0022
fun step(n: i64) -> i64 { return n - 3; }
fun main() {
    for i <- (0..10).by(step(3)) { print(f"{i} "); }
}
