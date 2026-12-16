//@ rule: fun.options
struct S { pub fun m(self: *Self) {} }
fun f(n: i64) -> String { return f"{n}"; }
fun g(s: *S) {
    region r {
        _ = f@(regoin: r)(1);               //~ S0050
        _ = f@(region: r, region: r)(1);    //~ S0050
        s.m@(size: 1)();                    //~ S0050
        println@(to: 1)("x");               //~ S0050
        _ = f@(region: 5)(1);               //~ S0010
        _ = f@(region: "r")(1);             //~ S0010
    }
}
