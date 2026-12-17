//@ rule: fun.list
import std.collections;

fun sum(xs: []i64) -> i64 {
    var total = 0;
    for x <- xs { total += x; }
    return total;
}
fun log(level: i64, words: []str = [], end: str = "!") {
    var n = 0;
    for w <- words { n += w.len() as i64; }
    println(f"{level} {words.len()} {n}{end}");
}
fun first![T: Copy](xs: []T) -> T { return xs[0]; }
fun count(xs: []Any) -> usize { return xs.len(); }
fun bytes(all: []String) -> usize {
    var n: usize = 0;
    for s <- all { n += s.len(); }
    return n;
}
fun clear(xs: []mut i64) { for i <- 0..xs.len() as i64 { xs[i] = 0; } }
fun passed_on(xs: []i64) -> i64 { return sum(xs) + sum(xs[1..]); }
struct Bag {
    n: usize;
    fun new(xs: []i64 = []) -> Self { return Bag.{ n: xs.len() }; }
    fun more(self: *Self, xs: []i64) -> usize { return self.n + xs.len(); }
}

fun main() {
    println(f"{sum([])} {sum([1])} {sum([1, 2, 3])}");
    var xs = [4, 5, 6];
    println(f"{sum(xs[..])} {sum(xs[..2])} {passed_on([1, 2, 3])}");
    log(1);
    log(2, words: ["a", "bc"]);
    log(end: ".", level: 4, words: ["a"]);
    println(f"{first([7, 8])} {first(["a"])} {count([1, "a", true])}");
    const s = String("abc");
    println(f"{bytes([move s, String("de")])}");
    var v = collections.Vec![i64]();
    v.push(10); v.push(20);
    println(f"{sum(v.as_slice())}");
    println(f"{Bag(xs: [1, 2]).n} {Bag().more([1, 2, 3])}");
    const f = sum;
    println(f"{f(xs[..])}");
    clear(xs[..]);
    println(f"{xs}");
}
