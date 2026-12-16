//@ rule: fun.call
fun add(a: i64) -> fun(i64) -> i64 {
    return fun[a](b: i64) -> i64 { return a + b; };
}

fun main() {
    println(f"{add(2)(3)(4)}"); //~ S0013
    println(f"{add(2)(3, 4)}"); //~ S0016
}
