//@ rule: op.iter
import std.collections;

/// Counts up to `end`.
struct Count {
    at: i64;
    end: i64;

    pub fun next(self: *mut Self) -> Option![i64] {
        if self.at == self.end {
            return Option![i64].None;
        }
        self.at += 1;
        return Option![i64].Some(self.at);
    }
}

/// Makes texts, and says when it is destroyed.
struct Words {
    left: i64;

    pub fun next(self: *mut Self) -> Option![String] {
        if self.left == 0 {
            return Option![String].None;
        }
        self.left -= 1;
        return Option![String].Some(String(f"word {self.left}"));
    }

    pub fun drop(self: *mut Self) {
        println("words gone");
    }
}

fun words(n: i64) -> Words {
    return Words.{ left: n };
}

/// Has both operators; `op iter` is the one that counts.
struct Both {
    items: [2]i64;
    op iter(self: *Self) -> Count { return Count.{ at: 100, end: 101 }; }
    op [..](self: *Self, from: usize, to: usize) -> []i64 { return self.items[from..to]; }
    pub fun len(self: *Self) -> usize { return 2; }
}

struct Part { pair: (i64, String); done: bool;
    pub fun next(self: *mut Self) -> Option![(i64, String)] {
        if self.done { return Option![(i64, String)].None; }
        self.done = true;
        return Option![(i64, String)].Some((self.pair.0, String(self.pair.1)));
    }
}

fun first_long(v: *collections.Deque![String], len: usize) -> *String {
    for x <- v {
        if x.len() >= len {
            return x.&;
        }
    }
    return v[0].&;
}

fun rest(it: *mut Count) -> i64 {
    var sum: i64 = 0;
    for n <- it {
        sum += n;
    }
    return sum;
}

fun main() {
    var v = collections.Vec![String]();
    v.push(String("a"));
    v.push(String("b"));
    for i, x <- v {
        println(f"{i} {x}");
    }
    const p = v.&;
    for x <- p {
        println(x);
    }

    // A variable goes on where the loop before it stopped.
    var c = Count.{ at: 0, end: 5 };
    for n <- c {
        if n == 2 { break; }
        println(n);
    } then {
        println("not reached");
    }
    for n <- c {
        if n == 4 { continue; }
        println(n);
    } then {
        println("then");
    } finally {
        println("finally");
    }
    var d = Count.{ at: 0, end: 4 };
    println(rest(d.&mut));
    for n <- d { println("empty by now"); }
    for i, n <- Count.{ at: 10, end: 12 } {
        println(f"{i}: {n}");
    }

    // What `next` makes belongs to the round; the iterator lives as long as the loop.
    for w <- words(3) {
        const mine = move w;
        println(mine);
        if mine == "word 1" { break; }
    }
    :outer for a <- words(2) {
        for b <- words(2) {
            println(f"{a} {b}");
            break :outer;
        }
    }
    for n <- Both.{ items: [1, 2] } { println(n); }
    for n, text <- Part.{ pair: (5, String("five")), done: false } {
        const mine = move text;
        println(f"{n} {mine}");
    }

    var q = collections.Deque![String](cap: 2);
    q.push_back(String("second"));
    q.push_front(String("1st"));
    for i, x <- q { println(f"{i} {x} {x.len()}"); }
    println(first_long(q.&, 5).*);

    var m = collections.HashMap![String, i64]();
    _ = m.insert(String("k"), 7);
    for key, value <- m { println(f"{key}={value}"); }
    for entry <- m { println(entry.1.*); }
    var sum: i64 = 0;
    var many = collections.HashMap![i64, i64]();
    for n <- 0..100 { _ = many.insert(n, n * 2); }
    for key, value <- many { sum += value - key; }
    println(sum);
    var s = collections.HashSet![str]();
    _ = s.insert("in");
    for x <- s { println(x); }
    var l = collections.List();
    l.push(1);
    for x <- l { println(x); }
    for x <- collections.HashSet![i64]() { println(x); } then { println("none"); }
}
