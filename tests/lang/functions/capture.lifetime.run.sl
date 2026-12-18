//@ rule: fun.environment
//@ rule: fun.capture
// How long a captured value lives. That copies share what they captured, and
// count together, is in capture.run.sl.
import std.core;

struct Note {
    name: str;
    fun drop(self: *mut Self) { println(f"drop {self.name}"); }
}

fun counter(start: i64) -> fun() -> i64 {
    const n = core.Cell(start);
    return fun[move n]() -> i64 { n.set(n.get() + 1); return n.get(); };
}

fun speaker(name: str) -> fun() {
    const note = Note.{ name: name };
    const speak = fun[move note]() { println(f"say {note.name}"); };
    println(f"return {name}");
    return speak;
}

fun copies() {
    var last: fun() = fun() { println("nothing"); };
    {
        const speak = speaker("shared");
        {
            const inner = speak;
            inner();
            println("inner copy ends");
        }
        last = speak;
        println("first copy ends");
    }
    last();
    println("last copy ends");
}

fun main() {
    const count = counter(1);
    const other = counter(1);
    println(f"{count()} {count()} {count()} {other()}");

    {
        const speak = speaker("once");
        speak();
        speak();
        println("block ends");
    }

    copies();

    {
        const note = Note.{ name: "unused" };
        const _never = fun[move note]() { println(note.name); };
        println("never called");
    }
    println("end");
}
