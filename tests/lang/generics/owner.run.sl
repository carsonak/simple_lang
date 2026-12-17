//@ rule: generic.owner
struct Box![T] {
    v: T;
    fun of(v: T) -> Self { return Box![T].{ v: move v }; }
    fun first![N: usize](a: [N]T) -> Self { for x <- move a { return Box![T].{ v: move x }; } panic("empty"); }
    fun pair![U](v: T, u: U) -> (Self, U) { return (Box![T].{ v: move v }, move u); }
}
enum Tree![T] { Leaf(T), Nil, fun leaf(v: T) -> Self { return Tree![T].Leaf(move v); } }

fun main() {
    println(Box.of(3).v);
    println(Box![u8].of(3).v);
    println(Box.of(v: String("s")).v);
    println(Box.first([1, 2]).v);
    println(Box.first([String("a"), String("b")]).v);
    println(Box![f32].first([2.5]).v);
    const (b, u) = Box.pair(1, "two");
    println(f"{b.v} {u}");
    match Tree.leaf('x') { Leaf(c) => { println(c); } Nil => {} }
}
