//@ rule: op.iter_move
import std.collections;

struct Noisy { name: i64; pub fun drop(self: *mut Self) { print(f"-{self.name} "); } }
fun noisy(n: i64) -> Noisy { return Noisy.{ name: n }; }

/// Each element that the loop leaves is destroyed once.
fun early(stop: i64) -> Option![i64] {
    const a = [noisy(1), noisy(2), noisy(3)];
    for x <- move a {
        if x.name == stop { return Option![i64].Some(x.name); }
    }
    return Option![i64].None;
}

struct Bag {
    a: [2]i64;
    op iter_move(self: Self) -> Taken { return Taken.{ a: self.a, at: 0 }; }
}
struct Taken { a: [2]i64; at: usize;
    pub fun next(self: *mut Self) -> Option![i64] {
        if self.at == 2 { return Option![i64].None; }
        self.at += 1;
        return Option![i64].Some(self.a[self.at - 1]);
    }
}

fun main() {
    println(f"{early(2).unwrap_or(0)}");
    println(f"{early(9).unwrap_or(0)}");
    var kept = collections.Vec![Noisy]();
    const a = [noisy(1), noisy(2)];
    for i, x <- move a { if i == 1 { kept.push(move x); } }
    println(f"kept {kept.len()}");
    for x <- move kept { print(f"{x.name} "); }
    println("");

    const v = collections.Vec.from([noisy(1), noisy(2), noisy(3)]);
    for x <- move v { if x.name == 2 { break; } }
    println("vec");
    const d = collections.Deque.from([noisy(1), noisy(2)]);
    for x <- move d { const mine = move x; print(f"{mine.name} "); }
    println("deque");
    const m = collections.HashMap.from([(1, noisy(1))]);
    for key, value <- move m { const mine = move value; print(f"{key} {mine.name} "); }
    println("map");
    const s = collections.HashSet.from([String("only")]);
    for text <- move s { const mine = move text; print(mine); }
    println(" set");
    for x <- Bag.{ a: [4, 5] } .a { print(f"{x} "); }
    const b = Bag.{ a: [4, 5] };
    for x <- move b { print(f"{x} "); }
    println("bag");
    const numbers = [1, 2];
    for x <- move numbers { const mine = move x; print(f"{mine} "); }
    println("");
}
