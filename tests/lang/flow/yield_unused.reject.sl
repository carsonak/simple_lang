//@ rule: flow.yield_unused
fun f(c: bool) {
    const d = { if c { yield 1; } };  //~ S0048
    if c { yield 1; } else { yield 2; }  //~ S0048
    region r { yield 3; }  //~ S0048
}
