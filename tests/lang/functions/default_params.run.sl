//@ rule: fun.defaults_params
import std.collections;
import std.core;

fun a() -> i64 { return 5; }

fun part(s: str, from: usize = 0, to: usize = s.len()) -> str { return s[from..to]; }
fun copy(path: str, name: String = String(path)) -> String { return name; }
// The parameter comes before the function of the same name.
fun nearest(a: i64, b: i64 = a) -> i64 { return b; }
fun chain(a: i64, b: i64 = a + 1, c: i64 = a * b, d: i64 = a + b + c) -> i64 { return d; }
fun size![T](items: []T, n: usize = items.len()) -> usize { return n; }
fun both(s: String, twice: String = f"{s}{s}") -> String { return f"{s} {twice}"; }
fun grow(v: *mut collections.Vec![i64], n: usize = v.len()) -> usize { v.push(1); return n + v.len(); }
fun fill(xs: []mut i64, first: i64 = xs[0]) { xs[1] = first; }
fun cell(c: core.Cell![i64], old: i64 = c.replace(9)) -> i64 { return old * 10 + c.get(); }
fun hidden(n: i64, m: i64 = { const n = 7; yield n; }) -> i64 { return n + m; }
fun lambda(n: i64, m: i64 = (fun[n](k: i64) -> i64 { return n * k; })(3)) -> i64 { return m; }
fun owns(move s: String, n: usize = s.len()) -> String { return f"{s}:{n}"; }
fun apply(f: fun(i64) -> i64, at_two: i64 = f(2)) -> i64 { return at_two; }
@[unsafe]
fun raw(p: RawPtr, q: i64 = ptr_read![i64](p)) -> i64 { return q; }

struct Buffer {
    len: usize;
    fun new(len: usize, half: usize = len / 2) -> Self { return Buffer.{ len: len + half }; }
    fun rest(self: *Self, from: usize, to: usize = self.len) -> usize { return to - from; }
    fun add(self: *mut Self, n: usize = self.len) { self.len += n; }
}
struct Pair![T] {
    x: T; n: i64;
    fun new(x: T, k: i64, n: i64 = k * 2) -> Self { return Pair![T].{ x: move x, n: n }; }
}

fun say(text: str, n: i64) -> i64 { println(text); return n; }
fun order(p: i64, q: i64 = say("q", p), r: i64 = say("r", q)) -> i64 { return p + q + r; }
fun slow(n: i64, m: i64 = wait cor twice(n)) -> i64 { return m; }
fun twice(n: i64) -> i64 { return n * 2; }

fun main() {
    println(f"{part("hello")} {part("hello", from: 1)} {part("hello", to: 2, from: 1)}");
    println(f"{copy("x/y")} {nearest(1)} {chain(2)} {chain(2, c: 1)}");
    println(f"{size([1, 2, 3])} {size(["a"])} {size(["a"], n: 9)}");
    println(both(String("ab")));
    var v: collections.Vec![i64];
    println(f"{grow(v.&mut)} {grow(v.&mut)}");
    var xs = [4, 0];
    fill(xs[..]);
    println(f"{xs[1]} {cell(core.Cell(4))} {hidden(1)} {lambda(5)} {owns(String("abc"))}");
    println(f"{apply(fun(x: i64) -> i64 { return x + 40; })}");
    var b = Buffer(8);
    b.add();
    println(f"{b.len} {b.rest(4)} {Pair("s", 4).n}");
    println(f"{order(say("p", 1))}");
    println(f"{order(r: say("r first", 2), p: say("then p", 1))}");
    println(f"{slow(21)} {wait cor chain(1)}");
    region {
        const inner = both(String("cd"));
        println(inner);
    }
}
