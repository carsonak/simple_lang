//@ rule: ref.outlive
// The owned value itself may leave the block; a view of a longer-lived one too.
fun main() {
    const pick = false;
    const kept = f"b {1}";
    const s = f"made {if pick { yield "a"; } else { yield kept as str; }}";
    const t = f"made {if pick { yield String("a"); } else { yield f"b {2}"; }}";
    println(s);
    println(t);
}
