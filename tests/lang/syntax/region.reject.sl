//@ rule: syntax.region
fun f() {
    region r(size: 4) {} //~ P0006
}
fun g() {
    region r[64] {} //~ P0006
}
fun h() {
    region (cap: 64) {} //~ P0006
}
fun i() {
    region [64] {} //~ P0006
}
