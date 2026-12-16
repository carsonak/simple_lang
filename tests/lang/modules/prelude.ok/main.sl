//@ rule: module.prelude
// A declaration of one's own comes first, and `core.Option` still names the other.
import a;
import std.core;
enum Option { Yes, No, }
fun main() {
    const mine = Option.Yes;
    match mine { Option.Yes => println("yes"), Option.No => println("no"), }
    const other: core.Option![i64] = a.one();
    println(f"{other.is_some()}");
}
