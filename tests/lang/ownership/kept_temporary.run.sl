//@ rule: drop.temporary
//@ rule: ref.outlive
struct Note { text: String; fun drop(self: *mut Self) { println(f"end of {self.text}"); } }
fun note(n: i64) -> Note { return Note.{ text: f"note {n}" }; }
fun main() {
    for i <- 0..2 {
        const p = note(i).&;
        const first = [f"a{i}", f"b{i}"][..];
        println(f"{p.text} {first[1]}");
    }
    var q = note(5).&mut;
    q.text.push_str("+");
    println(q.text);
}
