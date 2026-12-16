//@ rule: bind.tuple
fun f() {
    const (a, b) = (1, 2, 3); //~ S0010
    const (c, d) = 1;         //~ S0010
}
