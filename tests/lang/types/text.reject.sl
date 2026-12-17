//@ rule: type.text
fun main() {
    var s = String("abc");
    s[0] = 100; //~ S0005
    const c: char = s[0]; //~ S0010
    const n = "ab"["a"]; //~ S0010
    var kept = "";
    for part <- s { kept = part; } //~ S0010
    const t = str.from_utf8("a"); //~ S0010
    for x <- 5.0 { } //~ S0013
}
