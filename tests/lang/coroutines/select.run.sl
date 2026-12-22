//@ rule: chan.select
//@ matrix: workers=1,2,4,64 monitor=on,off
fun main() {
    const a = Chan![i64](cap: 1); const b = Chan![str](cap: 1);
    select { const v <- a { println(f"{v}"); } _ { println("empty"); } }
    a <- 7;
    select { const v <- a { println(f"{v}"); } const s <- b { println(s); } }
    select { b <- "sent" { println("sent"); } _ { println("full"); } }
    select { b <- "sent" { println("sent"); } _ { println("full"); } }
}
