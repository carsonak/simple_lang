//@ rule: chan.close
//@ matrix: workers=1,2,4
//@ rule: chan.try
import std.core;
struct Loud { n: i64; fun drop(self: *mut Self) { println(f"drop {self.n}"); } }
fun send_three(to: Chan![i64]) { for i <- 1..4 { to <- i; } to.close(); }
fun main() {
    // What a channel holds can still be received after it was closed.
    const ch = Chan![i64](cap: 2);
    ch <- 1; ch <- 2; ch.close(); ch.close();
    println(f"{ch.is_closed()} {<-ch} {ch.try_recv()} {ch.try_recv()}");

    // A loop ends with the channel.
    const numbers = Chan![i64](); const task = cor send_three(numbers);
    var sum = 0;
    for n <- numbers { sum += n; }
    wait task;
    println(f"{sum} {numbers.is_closed()}");

    const small = Chan![i64](cap: 1);
    println(f"{small.try_send(7)} {small.try_send(8)} {small.try_recv()} {small.is_closed()}");
    println(f"{Chan![i64]().try_send(1)}"); // nobody receives

    // A value that was not sent is destroyed, and so is one that nobody receives.
    const loud = Chan![Loud](cap: 1);
    println(f"{loud.try_send(Loud.{ n: 1 })} {loud.try_send(Loud.{ n: 2 })}");
}
