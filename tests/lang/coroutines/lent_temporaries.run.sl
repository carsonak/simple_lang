//@ rule: coroutine.wait
//@ matrix: level=0,3 workers=1,4
// A value without a name lives until the end of its statement. When the called function
// waits, its caller waits too, and other coroutines use the stack that both were on.

struct Pair { a: i64; b: i64; }
struct Named { name: String; fun show(self: *Self) { pass(); println(self.name[..]); } }
enum Shape { Dot, Line(i64), }
interface Speaks { fun speak(self: *Self); }
fits Speaks for Pair { fun speak(self: *Self) { pass(); println(self.a + self.b); } }

/// Overwrites the stack of whoever runs next.
fun scribble(n: i64) -> i64 {
    var noise = [n; 64];
    for i <- 0..64 { noise[i] = noise[i] * 31 + i; }
    return noise[7] + noise[63];
}
fun pass() { for i <- 0..3 { _ = wait cor scribble(i); yield; } }

fun texts(all: []str) -> usize {
    var length: usize = 0;
    for text <- all { pass(); print(f"{text} "); length += text.len(); }
    println("");
    return length;
}
fun pointer(at: *Pair) { pass(); println(at.a * 10 + at.b); }
fun shape(at: *Shape) {
    pass();
    match at.* { Shape.Line(n) => println(n), Shape.Dot => println("dot"), }
}
fun nested(all: [][2]i64) { pass(); println(all[0][1] + all[1][0]); }
fun speak(who: *Speaks) { who.speak(); }
fun through(f: fun([]i64) -> i64, seed: i64) -> i64 { return f([seed, seed + 1]); }
fun sum(all: []i64) -> i64 { pass(); return all[0] + all[1]; }

struct Empty {}
fun count![T](all: []T) -> usize { pass(); return all.len(); }
fun count_numbers(all: []i64) -> usize { return count(all); }

fun main() {
    println(texts(["one", "two", "three"]));
    match texts(["four"]) { 4 => println("four"), _ => println("wrong"), };
    if texts(["if"]) == 2 { println("yes"); }
    pointer(Pair.{ a: 1, b: 2 }.&);
    shape(Shape.Line(5).&);
    nested([[1, 2], [3, 4]]);
    Named.{ name: String("named") }.show();
    speak(Pair.{ a: 3, b: 4 }.& as *Speaks);
    println(through(sum, 20));
    println(sum([1, 2]) + sum([sum([3, 4]), 5]));
    // A new value in each turn, which has the same place.
    for i <- 0..3 { println(sum([i, i])); }
    println(wait cor texts(["in", "a", "task"]));
    // Values without a size, with and without a name.
    println(count_numbers([]) + count([Empty.{}]));
    const none: [0]i64 = [];
    println(count_numbers(none[..]));
}
