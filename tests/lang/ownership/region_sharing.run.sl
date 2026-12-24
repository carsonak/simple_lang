//@ rule: region.share
//@ matrix: workers=1,4 level=0,2
// Whatever goes to another task, or to a place that may outlive the region, takes no memory of the
// region along.
import std.collections;
import std.core;
import std.sync;

type Texts = collections.Vec![String];

fun texts(n: i64) -> Texts {
    var out = collections.Vec![String]();
    for i <- 0..n { out.push(f"text number {i}"); }
    return out;
}

// Uses the memory of the region that has just ended.
fun overwrite() {
    region other {
        var noise = collections.Vec![String]();
        for i <- 0..200 { noise.push(f"something else that overwrites {i}"); }
        if noise.len() != 200 { println("no noise"); }
    }
}

fun show(name: str, all: *Texts) {
    println(f"{name}: {all.len()} {all[0]} {all[all.len() - 1]}");
}

fun later(start: Chan![()], all: Texts) -> Texts {
    <-start;
    var own = move all;
    own.push(String("one more"));
    return own;
}

// The region is the caller's here.
fun send(to: Chan![Texts]) {
    to <- texts(20);
}

fun grow(all: Texts) -> i64 {
    var own = move all;
    for i <- 0..2000 { own.push(f"added {i}"); }
    var bytes = 0;
    for text <- own { bytes += text.len() as i64; }
    return bytes;
}

fun main() {
    const channel = Chan![Texts](cap: 4);
    region r {
        channel <- texts(20);
        println(channel.try_send(texts(20)));
        select { channel <- texts(20) { println("selected"); } }
        send(channel);
    }
    overwrite();
    for _ <- 0..4 { show("channel", (<-channel).&); }

    const start = Chan![()](cap: 1);
    var task = Option![Task![Texts]].None;
    region r { task = Option.Some(cor later(start, texts(20))); }
    overwrite();
    start <- ();
    match move task {
        Some(t) => { show("task", (wait t).&); },
        None => {},
    }

    const cell = core.Cell(texts(1));
    var shared = Option![sync.Arc![Texts]].None;
    var counted = Option![core.Rc![Texts]].None;
    region r {
        cell.set(texts(20));
        shared = Option.Some(sync.Arc(texts(20)));
        counted = Option.Some(core.Rc(texts(20)));
    }
    overwrite();
    show("cell", cell.replace(texts(1)).&);
    match shared { Some(all) => { show("arc", all.*.&); }, None => {}, }
    match counted { Some(all) => { show("rc", all.*.&); }, None => {}, }

    // Both sides grow what was one region's.
    region r {
        const own = texts(5);
        const other = cor grow(texts(5));
        const mine = grow(move own);
        println(mine == wait other);
    }
}
