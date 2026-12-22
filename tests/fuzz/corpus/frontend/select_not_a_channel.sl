//@ rule: chan.select
fun main() {
    const a = Chan![i64](cap: 1); const b = Chan![str](cap: 1);
    select { const v <- a { println(f"{v}"); } _ { println("empty"); } }
    a <- 7;
    select { const v <- a { println(f"{v}"); } const s <- b { println(s); } }
    select { Chan <- "sent" { println("sent"); } _ { println("full"); } }
    select { b <- "sent" { println("sent"); } _ { println("full"); } }
}
