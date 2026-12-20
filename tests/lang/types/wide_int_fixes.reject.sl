//@ rule: type.wide
fun main() {
    var a: i513;            //~ S0006
    var b: u513;            //~ S0006
    var c: i65535;          //~ S0006
    var d: i08;             //~ S0006
    _ = i64.min(1);         //~ S0016
}
