//@ rule: ref.outlive
//@ rule: ref.change
import std.collections;
import std.sync;
struct Note { text: str; fun drop(self: *mut Self) { println(self.text); } }
struct Pointer { p: *i64; fun drop(self: *mut Self) { println(self.p.*); } }
fun work(s: *String) { println(s.*); }
fun hand_out(text: str) -> Note { const note = Note.{ text: text }; return note; }

fun declared_after() {
    const text = f"line {1}";
    const note = Note.{ text: text[..] };
    println(note.text.len());
}
fun ended_before() {
    const text = f"line {2}";
    { const note = Note.{ text: text[..] }; _ = note.text.len(); }
    const other = Note.{ text: text[..] };
    drop(move other);
    drop(move text);
}
fun on_one_path(early: bool) {
    const text = f"line {3}";
    const note = hand_out(text[..]);
    if early { drop(move note); return; }
    println("late");
}
// A list of references has a destructor, but that does not use them.
fun list_of_references() {
    var all = collections.Vec![*i64]();
    const n = 4;
    all.push(n.&);
    println(all[0].*);
}
// Neither does a closure that only has references.
fun closure() {
    var act = fun() -> i64 { return 0; };
    const n = 5;
    act = fun[n.&]() -> i64 { return n.*; };
    println(act());
}
fun changed_after() {
    var list = collections.Vec.from([6]);
    { const _p = Pointer.{ p: list[0].& }; }
    list.clear();
}
fun tasks() {
    var all = collections.Vec![Task![()]]();
    const text = f"line {7}";
    all.push(cor work(text.&));
    for t <- move all { wait t; }
}
fun guards() {
    const m = sync.Mutex(8);
    { m.lock().* += 1; }
    const g = m.lock();
    println(g.*);
}
fun main() {
    declared_after(); ended_before(); on_one_path(true); on_one_path(false);
    list_of_references(); closure(); changed_after(); tasks(); guards();
}
