//@ rule: expr.power
fun main() {
    const n = 3;
    println(-2 ** 2);                   //~ P0020
    println(-n ** 2);                   //~ P0020
    println(+n ** 2);                   //~ P0020
    println(~n ** 2);                   //~ P0020
    println(-n as i64 ** 2);            //~ P0020
    println(2 ** -n ** 2);              //~ P0020
}
