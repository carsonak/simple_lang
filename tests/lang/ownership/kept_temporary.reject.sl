//@ rule: drop.temporary
//@ rule: ref.outlive
fun make() -> String { return f"a text on the heap {1 + 1}"; }
fun main() {
    var kept: str = "";
    { const p = make().&; kept = p[..]; }
    println(kept); //~ S0041
    const first = String("first");
    var last = first.&;
    for i <- 0..2 { const p = f"{i}".&; last = p; }
    println(last.*); //~ S0041
}
