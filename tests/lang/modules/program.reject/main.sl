//@ rule: module.program

// Another program of the directory shows nothing to this one.
fun main() {
    println(shared());
    println(only_there()); //~ S0006
}
