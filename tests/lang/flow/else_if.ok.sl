//@ rule: flow.else_if
fun main() {
    const x = 1;
    if x > 1 {
        println("more");
    } else if x == 1 {
        println("one");
    } else {
        println("less");
    }
}
