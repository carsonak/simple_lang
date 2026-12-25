//@ rule: chan.close
//@ matrix: workers=1,2,4
// The buffer is a ring: what was sent after it wrapped around is destroyed with the channel, too.
struct Loud { n: i64; fun drop(self: *mut Self) { println(f"drop {self.n}"); } }
fun fill(received: i64) {
    const ch = Chan![Loud](cap: 3);
    for i <- 1..4 { ch <- Loud.{ n: i }; }
    for i <- 0..received {
        println(f"got {(<-ch).n}");
        ch <- Loud.{ n: 10 + i };
    }
    println("end");
}
fun main() { fill(1); fill(2); fill(4); }
