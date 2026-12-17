//@ rule: op.compare
import std.collections;
import std.core;
struct Score { name: String; points: i64; op <=>(self: *Self, other: *Self) -> Ordering { return other.points <=> self.points; } }
fun main() {
    var scores = collections.Vec![Score]();
    for name, points <- [1, 3, 2, 3] { scores.push(Score.{ name: f"p{name}", points: points }); }
    collections.sort(scores[..]);
    for s <- scores[..] { println(f"{s.name} {s.points}"); }
    var words = [String("b"), String("c"), String("a")];
    collections.sort(words[..]);
    println(f"{words[0]}{words[1]}{words[2]}");
    collections.sort(words[1..]);
    var floats = [2.5, 0.0 / 0.0, -1.0];
    collections.sort_by(floats[..], core.compare_floats);
    println(f"{floats}");
    var none: collections.Vec![i64];
    collections.sort(none[..]);
    collections.sort_by(none[..], fun(a: *i64, b: *i64) -> Ordering { return b.* <=> a.*; });
}
