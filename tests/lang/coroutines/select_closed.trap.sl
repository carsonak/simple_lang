//@ rule: chan.select
//@ trap: RT0009
fun main() {
    const ch = Chan![i64]();
    ch.close();
    select { const v <- ch { println(v); } }
}
