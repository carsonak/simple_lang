//@ rule: coroutine.deadlock
//@ trap: RT0026
fun main() {
    const a = Chan![i64](); const b = Chan![i64]();
    select {
        const v <- a { println(v); }
        const v <- b { println(v); }
    }
}
