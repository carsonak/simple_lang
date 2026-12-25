//@ rule: module.program

// The files beside this one that have no `main` belong to it, without an import. `other.sl` is a
// program of its own.

const NAME = "first";

fun main() {
    println(greet(NAME));
    println(f"{Point.{ x: 3, y: 4 }.sum()}");
}
