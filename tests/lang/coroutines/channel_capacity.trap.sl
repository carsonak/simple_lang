//@ rule: chan.close
//@ trap: RT0025
fun main() {
    var capacity = 1;
    capacity -= 2;
    const ch = Chan![i64](cap: capacity);
    ch <- 1;
}
