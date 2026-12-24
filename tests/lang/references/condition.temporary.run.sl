//@ rule: ref.outlive
//@ rule: drop.temporary
fun keep(into: *mut str, text: str) -> bool { into.* = text; return true; }
fun main() {
    const owned = f"kept {1}";
    var held: str = "";
    if keep(held.&mut, owned[..]) and f"text {2}".len() == 6 { println(held); }
    var rounds = 0;
    for f"round {rounds}".len() == 7 and rounds < 2 { rounds += 1; }
    println(rounds);
}
