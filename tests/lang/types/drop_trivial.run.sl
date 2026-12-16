//@ rule: drop.call
struct Noisy { id: i64; fun drop(self: *mut Self) { println(f"drop {self.id}"); } }
fun main() {
    const a = Noisy.{ id: 1 };
    drop(move a);
    println("after");
}
