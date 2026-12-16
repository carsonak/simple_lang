//@ rule: module.alias
import a;
import b as a; //~ S0001
fun main() {
    println(f"{a.one()}");
    println(f"{b.two()}"); //~ S0006
    println(f"{other.two()}"); //~ S0006
}
