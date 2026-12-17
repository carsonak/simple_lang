//@ rule: op.iter
import std.collections;

struct Bad { n: i64; pub fun next(self: *mut Self) -> i64 { return self.n; } }
struct Count { at: i64; pub fun next(self: *mut Self) -> Option![i64] { self.at += 1; return Option![i64].Some(self.at); } }
struct Number { n: i64; op iter(self: *Self) -> i64 { return 1; } } //~ S0060
struct Changes { n: i64; op iter(self: *mut Self) -> Count { return Count.{ at: 1 }; } } //~ S0060
struct NoNext { n: i64; op iter(self: *Self) -> Bad { return Bad.{ n: 1 }; } } //~ S0060

fun main() {
    const c = Count.{ at: 0 };
    for x <- c { break; } //~ S0005
    for x <- Bad.{ n: 1 } {} //~ S0013
    for x <- 5 {} //~ S0013
    for x <- "text" {} //~ S0013
    var m = collections.HashMap![String, i64]();
    for key, value <- m { value = 2; } //~ S0005
    for key, value <- m { const k = move key; } //~ S0024
    for x <- 0..3 { x = 2; } //~ S0005
}
