//@ rule: dup.fit
// Types whose parts all fit `Dup` fit it automatically, and `Copy` implies `Dup`.
import std.core;
import std.collections;
import std.sync;

struct Boxed {
    name: String;
    pair: (i64, String);
    items: [2]String;
    tag: Union![i64, String];
}

enum Choice {
    Empty,
    Named(String),
}

struct WithDrop {
    val: String;

    fun drop(self: *mut Self) {}
}

fits core.Dup for WithDrop {
    fun dup(self: *Self) -> Self {
        return WithDrop.{ val: self.val.dup() };
    }
}

struct Node {
    val: i64;
    next: Option![core.Owned![Node]];
}

fun make_dup![T: core.Dup](x: *T) -> T {
    return x.dup();
}

fun dup_copy![T: Copy](x: *T) -> T {
    return make_dup(x);
}

fun main() {
    const b = Boxed.{
        name: String("alpha"),
        pair: (7, String("beta")),
        items: [String("one"), String("two")],
        tag: String("u") as Union![i64, String],
    };
    const b2 = b.dup();
    println(f"{b2.name} {b2.pair.0} {b2.pair.1} {b2.items[0]} {b2.items[1]}");

    const c = Choice.Named(String("ok"));
    const c2 = make_dup(c.&);
    match c2 {
        Choice.Empty => println("empty"),
        Choice.Named(s) => println(f"{s}"),
    }

    const wd = WithDrop.{ val: String("drop-ok") };
    const wd2 = wd.dup();
    println(f"{wd2.val}");

    const n = Node.{
        val: 1,
        next: Option![core.Owned![Node]].Some(core.Owned(Node.{ val: 2, next: Option![core.Owned![Node]].None })),
    };
    const n2 = make_dup(n.&);
    println(f"{n2.val}");

    const a = sync.Arc(sync.Mutex(10));
    const a2 = a.dup();
    println(f"{a.strong_count()} {a2.strong_count()}");

    const ch = Chan![i64](cap: 2);
    const ch2 = ch.dup();
    ch <- 42;
    println(f"{<-ch2}");

    const num: i64 = 99;
    println(f"{dup_copy(num.&)}");

    region r {
        const s = String("in-region");
        const s2 = s.dup();
        println(f"{s2}");
    }

    var words = collections.Vec![String]();
    words.push(String("z"));
    words.push(String("a"));
    var sorted_words = collections.copy_of(words[..]);
    collections.sort_by(sorted_words[..], fun(x: *String, y: *String) -> Ordering {
        return core.compare(x.*[..].&, y.*[..].&);
    });
    println(f"{words[0]} {sorted_words[0]}");
}
