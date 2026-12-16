//@ rule: flow.yield
//@ rule: flow.yield_outside
fun f(c: bool) {
    const a = if c { yield 1; };                    //~ S0032
    const b = if c { yield 1; } else { yield "a"; }; //~ S0010
    yield 1;                                        //~ S0011
}
