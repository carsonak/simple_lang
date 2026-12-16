//@ rule: generic.infer
fun make![T]() -> Option![T] { return Option.None; }
fun f() {
    const b = Option.None; //~ S0022
    const c = make();           //~ S0022
    const d = make;             //~ S0022
}
