//@ rule: flow.for_range
fun main() {
    for i <- 2..5 { print(f"{i} "); }
    for i, x <- ["a", "b"] { print(f"{i}{x} "); }
    for _i <- 3..3 { print("never"); }
    println("");
}
