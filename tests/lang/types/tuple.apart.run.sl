//@ rule: bind.tuple
/// Elements with a destructor move into the variables.
struct Noisy { name: str; pub fun drop(self: *mut Self) { println(f"drop {self.name}"); } }
fun pair() -> (i64, String) { return (1, String("a text that is not short at all")); }
fun two() -> (Noisy, Noisy) { return (Noisy.{ name: "a" }, Noisy.{ name: "b" }); }
fun main() {
    const (n, text) = pair();
    println(f"{n} {text}");
    {
        var (a, b) = two();
        const c = move a;
        println(f"{c.name} {b.name}");
    }
    const (_, last) = two();
    println(last.name);
}
