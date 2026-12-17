//@ rule: generic.owner
struct Box![T] {
    v: T;
    fun of(v: T) -> Self { return Box![T].{ v: move v }; }
    fun first![N: usize](a: [N]T) -> Self { for x <- move a { return Box![T].{ v: move x }; } panic("empty"); }
    fun one() -> i64 { return 1; }
}
fun main() {
    _ = Box.one(); //~ S0022
    _ = Box.first([]); //~ S0022
    _ = Box.of(); //~ S0016
    _ = Box.of(w: 1); //~ S0056
}
