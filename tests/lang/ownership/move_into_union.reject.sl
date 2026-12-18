//@ rule: move.use_after
struct Note { text: String; }

fun length(u: Union![Note, i64]) -> i64 {
    return match u { n: Note => n.text.len() as i64, i: i64 => i, };
}

fun main() {
    const n = Note.{ text: String("abc") };
    assert(length(move n) == 3);
    assert(length(move n) == 3); //~ S0012
}
