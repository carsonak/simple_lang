//@ rule: ref.outlive
//@ rule: drop.temporary
fun keep(into: *mut str, text: str) -> bool { into.* = text; return true; }
fun main() {
    var held: str = "";
    if keep(held.&mut, f"a text on the heap {1}"[..]) { println(held); } //~ S0041
    var other: str = "";
    if other.len() > 9 { return; } else if keep(other.&mut, f"a text on the heap {2}"[..]) { println(other); } //~ S0041
    var third: str = "";
    for keep(third.&mut, f"a text on the heap {3}"[..]) { println(third); break; } //~ S0041
}
