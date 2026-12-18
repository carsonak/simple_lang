//@ rule: warn.mixed_scripts
//@ flags: --deny-warnings
fun main() {
    const pаy = 1; //~ W0009
    println(pаy);
}
