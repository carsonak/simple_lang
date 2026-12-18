//@ rule: warn.condition
//@ flags: --deny-warnings
fun main() {
    if true { println("always"); } //~ W0004
    if 1 > 2 { println("never"); } else if not false { println("always"); } //~ W0004 W0004
    var n = 0;
    for true { n += 1; if n == 3 { break; } } //~ W0004
}
