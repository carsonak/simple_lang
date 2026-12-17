//@ rule: output.buffer
//@ trap: RT0018
extern "C" fun close(file: i32) -> i32;
@[unsafe]
fun main() {
    _ = close(1);
    println("lost");
}
