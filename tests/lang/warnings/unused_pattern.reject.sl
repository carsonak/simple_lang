//@ rule: warn.unused
//@ flags: --deny-warnings
fun f() -> Option![i64] { return Option![i64].Some(1); }

fun main() {
    if const Some(
        value //~ W0001
    ) = f() {
        println("some");
    }
}
