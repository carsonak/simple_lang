//@ rule: format.spec
fun f(a: i64, b: f64) {
    println(f"{a:q}");     //~ P0012
    println(f"{b:.f}");    //~ P0012
    println(f"{b:.2fx}");  //~ P0012
}
