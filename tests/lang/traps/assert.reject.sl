//@ rule: trap.assert
fun main() {
    assert(1); //~ S0010
    assert(1 == "a"); //~ S0028
    const x = assert(true); //~ S0010
    var i = 0;
    assert(true, "why"); //~ S0016
    assert(true, msg: 1); //~ S0010
    const s = String("a");
    drop(move s);
    assert(true, msg: s); //~ S0012
}
