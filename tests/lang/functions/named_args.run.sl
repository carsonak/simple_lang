//@ rule: fun.names
import std.collections;

struct Log {
    lines: i64;
    fun new(lines: i64 = 0) -> Self { return Log.{ lines: lines }; }
    fun add(self: *mut Self, text: str, level: i64 = 1, indent: i64 = 0) -> i64 {
        self.lines += 1;
        println(f"{self.lines} {text} level {level} indent {indent}");
        return self.lines;
    }
}

fun area(width: i64, height: i64) -> i64 { return width * 100 + height; }
fun all(a: i64 = 1, b: i64 = 2) -> i64 { return a * 10 + b; }
fun pair![A, B](first: A, second: B, times: i64 = 1) -> B { return second; }

fun main() {
    var log = Log(lines: 4);
    _ = log.add("a");
    _ = log.add("b", indent: 3);
    _ = log.add("c", indent: 3, level: 2);
    _ = log.add(text: "d", level: 5);
    println(f"{area(2, height: 3)} {area(height: 3, width: 2)}");
    println(f"{all()} {all(b: 5)} {all(b: 5, a: 4)}");
    println(f"{pair(second: "x", first: 1)} {pair![i64, i64](1, 2, times: 3)}");
    // A function value takes every argument by its place.
    const f = all;
    println(f"{f(7, 8)}");
    var v = collections.Vec![i64](cap: 3);
    v.push(1);
    const queue = Chan![i64](cap: 1);
    queue <- 5;
    println(f"{v.cap()} {v.len()}");
    assert(v.len() == 1, msg: "one was pushed");
}
