//@ rule: module.alias
import a as other;
import b;
import std.core;
fun main() {
    const p: other.Pair = other.Pair.{ x: b.two() };
    match other.none() {
        core.Option.Some(x) => println(f"{x}"),
        core.Option.None => println(f"{other.one()} {p.x}"),
    }
}
