//@ rule: generic.arity
// Each list of type arguments makes a type of its own, however alike the
// arguments are spelt. A `()` takes no bytes, unlike an empty slice.
struct G![A, B] { a: A; b: B; }
struct Box![T] { item: T; }
struct Two { n: i64; }
struct _Two { one: u8; }
fun main() {
    const x = G![[](), []i64].{ a: [], b: [] };
    const y = G![(), [][]i64].{ a: (), b: [] };
    println(f"{size_of![G![[](), []i64]]()} {size_of![G![(), [][]i64]]()}");
    println(f"{x.b.len()} {y.b.len()}");
    const two = Two.{ n: 2 };
    const lent = Box![*Two].{ item: two.& };
    const named = Box![_Two].{ item: _Two.{ one: 7 } };
    println(f"{size_of![Box![*Two]]()} {size_of![Box![_Two]]()}");
    println(f"{lent.item.n} {named.item.one}");
}
