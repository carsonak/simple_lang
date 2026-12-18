//@ rule: trap.assert
fun noisy() -> str { println("made"); return "never"; }
fun main() {
    const s = String("kept");
    // Only a false condition needs the message.
    assert(s.len() == 4, msg: noisy());
    assert(true, msg: { const _t = move s; yield "gone"; });
    println(s);
}
