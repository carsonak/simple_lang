//@ rule: warn.condition
//@ flags: --deny-warnings
// A named constant is a switch, and may be the same each time.
const VERBOSE = false;
fun main() {
    if VERBOSE { println("details"); }
    var n = 0;
    for { n += 1; if n == 3 { break; } }
    for n < 5 { n += 1; }
}
