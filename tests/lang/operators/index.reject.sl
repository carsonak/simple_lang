//@ rule: op.place
import std.collections;
struct Squares { n: i64; op [](self: *Self, i: i64) -> *i64 { return self.n.&; } }
struct Slots { n: i64; op []mut(self: *mut Self, i: i64) -> *mut i64 { return self.n.&mut; } } //~ S0060
struct ByValue { n: i64; op [](self: *Self, i: i64) -> i64 { return self.n; } } //~ S0060
struct Other {
    n: i64;
    x: f64;
    op [](self: *Self, i: i64) -> *i64 { return self.n.&; }
    op []mut(self: *mut Self, i: i64) -> *mut f64 { return self.x.&mut; } //~ S0060
}
struct Parts { n: [2]i64; op [..](self: *Self, from: usize, to: usize) -> []i64 { return self.n[from..to]; } } //~ S0060
struct Plain { n: i64; }
fun fill(xs: []mut i64) { xs[0] = 1; }
fun read(v: *collections.Vec![i64]) { v[0] = 1; } //~ S0005
fun main() {
    var s = Squares.{ n: 1 };
    s[0] = 2; //~ S0005
    s[0].&mut.* = 2; //~ S0005
    const v = collections.Vec![i64]();
    v[0] = 2; //~ S0005
    fill(v[..]); //~ S0005
    println(Plain.{ n: 1 }[0]); //~ S0013
    var w = collections.Vec![i64]();
    println(w["a"]); //~ S0010
    const part = w[..];
    part[0] = 1; //~ S0005
    var names = collections.Vec![String]();
    const taken = names[0]; //~ S0024
}
