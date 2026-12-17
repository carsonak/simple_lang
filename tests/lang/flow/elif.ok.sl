//@ rule: flow.elif
fun main() { const x = 1; if x > 1 { println("more"); } elif x == 1 { println("one"); } else { println("less"); } }
