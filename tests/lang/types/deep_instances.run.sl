//@ rule: type.size
// Each type holds the one before twice, so a walk that goes to each part anew would never end.
struct Two![T] { a: T; b: T; }
type A![T] = Two![Two![Two![Two![T]]]];
type B![T] = A![A![A![A![T]]]];
fun size![T](p: *T) -> i64 { return 1; }
struct Tree![T] { value: T; next: Option![*Tree![T]]; }
fun main() {
    const deep: Option![*B![B![String]]] = Option.None;
    println(size(deep.&));
    const leaf = Tree![i64].{ value: 3, next: Option.None };
    const root = Tree![i64].{ value: 4, next: Option.Some(leaf.&) };
    println(root.value);
}
