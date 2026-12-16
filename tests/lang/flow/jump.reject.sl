//@ rule: flow.jump
fun f() {
    break;                    //~ S0011
    for { continue :other; }  //~ S0011
}
