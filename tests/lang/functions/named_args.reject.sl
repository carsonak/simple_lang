//@ rule: fun.names
struct P { x: i64; fun at(self: *Self, i: i64, n: i64 = 1) -> i64 { return i * n; } }
enum E { One(i64), }
interface Run { fun run(self: *Self, n: i64) -> i64; }
fun f(a: i64, b: i64 = 2, c: i64 = 3) -> i64 { return a + b + c; }
fun run_it![T: Run](r: *T) -> i64 { return r.run(n: 1); } //~ S0056
fun g(p: *P) {
    _ = f(1, 2);             //~ S0016
    _ = f(1, d: 2);          //~ S0056
    _ = f(1, b: 2, b: 3);    //~ S0056
    _ = f(1, a: 3);          //~ S0056
    _ = f(b: 2, 1);          //~ S0056
    _ = f(b: 2);             //~ S0016
    _ = f(1, b: "x");        //~ S0010
    _ = p.at(1, 2);          //~ S0016
    const h = f;
    _ = h(1, 2, c: 3);       //~ S0056
    _ = E.One(value: 1);     //~ S0056
    _ = Region(size: 3);     //~ S0056
    _ = Chan![i64](3);       //~ S0016
    assert(true, text: "a"); //~ S0056
    println(text: "a");      //~ S0056
}
