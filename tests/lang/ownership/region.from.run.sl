//@ rule: region.move_out
import std.collections;
/// `Type.from` takes its memory where `Type()` does, and leaves a region as every value.
fun made(n: i64) -> collections.HashMap![String, collections.Vec![i64]] {
    region r {
        const inside = collections.HashMap.from([(f"a{n}", collections.Vec.from([n, n + 1])),
                                                 (f"b{n}", collections.Vec.from([n]))]);
        return move inside;
    }
}
fun queue() -> collections.Deque![String] {
    var out = collections.Deque![String]();
    region r {
        out = collections.Deque.from([String("first"), f"second {1}"]);
    }
    return move out;
}
fun handed() -> collections.Vec![String] { return collections.Vec.from([f"handed {2}"]); }
fun main() {
    var m = made(4);
    _ = m.insert(String("c"), collections.Vec![i64]());
    println(f"{m.len()} {m[f"a{4}" as str].len()} {m[f"b{4}" as str][0]}");
    var q = queue();
    q.push_back(String("third"));
    for text <- move q { println(text); }
    region r {
        const v = handed@(region: r)();
        println(v[0]);
    }
}
