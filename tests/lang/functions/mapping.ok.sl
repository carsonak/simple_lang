//@ rule: unsafe.call
import std.fs;

@[unsafe]
fun size_of_file(path: str) -> usize {
    return match fs.Mapping.open(path) {
        Ok(m) => m.len(),
        Err(_) => 0,
    };
}

fun main() {
    println(size_of_file("data.bin"));
}
