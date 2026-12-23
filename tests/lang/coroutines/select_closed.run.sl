//@ rule: chan.select
//@ matrix: workers=1,2,4
import std.collections;
fun main() {
    const ch = Chan![String](cap: 1);
    ch <- String("text"); ch.close();
    for _ <- 0..2 {
        select { const v, ok <- ch { println(f"{ok} '{v}'"); } }
    }
    // The zero value of the type, not only empty memory.
    const big = Chan![bigint](); big.close();
    select { const n, ok <- big { println(f"{ok} {n + 1}"); } }
    const lists = Chan![collections.Vec![i64]](); lists.close();
    select { const list, ok <- lists { var all = move list; all.push(4); println(f"{ok} {all.len()}"); } }
    // Without a name for the value there needs to be no zero value.
    const refs = Chan![fun() -> i64](); refs.close();
    select { const _, ok <- refs { println(ok); } }
}
