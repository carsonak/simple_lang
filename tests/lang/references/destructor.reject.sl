//@ rule: ref.outlive
//@ rule: ref.change
// Destroying a value counts as a use of what its destructor can reach.
import std.collections;
import std.io;
import std.sync;
struct Note { text: str; fun drop(self: *mut Self) { println(self.text); } }
struct Pointer { p: *i64; fun drop(self: *mut Self) { println(self.p.*); } }
struct Holder { note: Note; }
fun work(s: *String) { println(s); }

fun ends_first() {
    var note = Note.{ text: "none" }; //~ S0041
    const text = f"line {1}";
    note.text = text[..];
}
fun ends_first_in_a_field() {
    var holder = Holder.{ note: Note.{ text: "none" } }; //~ S0041
    const text = f"line {1}";
    holder.note.text = text[..];
}
fun ends_first_in_a_list() {
    var notes = collections.Vec![Note](); //~ S0041
    const text = f"line {1}";
    notes.push(Note.{ text: text[..] });
}
fun ends_before_return() -> i64 {
    var note = Note.{ text: "none" }; //~ S0041
    const text = f"line {1}";
    note.text = text[..];
    return 1;
}
fun in_a_round() {
    for i <- 0..2 {
        var note = Note.{ text: "none" }; //~ S0041
        const text = f"line {i}";
        note.text = text[..];
        if i == 0 { continue; }
    }
}
fun moved_away() {
    const text = f"line {1}";
    const _note = Note.{ text: text[..] }; //~ S0042
    drop(move text);
}
fun changed() {
    var list = collections.Vec.from([1, 2, 3]);
    const _p = Pointer.{ p: list[0].& }; //~ S0042
    list.clear();
}
fun region_ends() {
    var note = Note.{ text: "none" }; //~ S0041
    region r {
        const text = f"line {1}";
        note.text = text[..];
    }
}
fun replaced() {
    var note = Note.{ text: "none" };
    {
        const text = f"line {1}";
        note.text = text[..];
    }
    note = Note.{ text: "other" }; //~ S0041
}
fun guard() {
    const m = sync.Mutex(5);
    const _g = m.lock(); //~ S0042
    drop(move m);
}
fun guard_declared_first() {
    var g: Option![sync.MutexGuard![i64]] = Option.None; //~ S0041
    const m = sync.Mutex(5);
    g = Option.Some(m.lock());
}
fun task() {
    var t: Option![Task![()]] = Option.None; //~ S0041
    const text = f"line {1}";
    t = Option.Some(cor work(text.&));
}
fun in_a_closure() {
    var act = fun() -> i64 { return 0; }; //~ S0041
    const text = f"line {1}";
    const note = Note.{ text: text[..] };
    act = fun[move note]() -> i64 { return note.text.len() as i64; };
}
