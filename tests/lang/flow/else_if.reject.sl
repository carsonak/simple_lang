//@ rule: flow.else_if
fun main() {
    const x = 1;
    if x > 1 {
        println("more");
    } elif x == 1 { //~ P0001
        println("one");
    } else {
        println("less");
    }
}
