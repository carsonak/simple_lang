//@ rule: unsafe.call
import std.fs;

fun main() {
    _ = fs.Mapping.open("data.bin"); //~ S0038
}
