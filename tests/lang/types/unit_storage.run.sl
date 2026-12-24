//@ rule: type.size
//@ matrix: level=0,2
// `()` takes no bytes in a field, an array, or memory that a container asked for. An empty struct
// takes one there.
import std.collections;
import std.core;

struct Empty { }
struct Marked { mark: (); number: i64; }
enum Answer { Yes(()), No }

fun look(marked: *Marked, mark: *(), marks: []()) {
    marked.mark;
    mark.*;
    marks[0];
    println(f"{marks.len()} {marked.number}");
}

fun main() {
    println(f"{size_of![()]()} {size_of![[4]()]()} {size_of![Empty]()} {size_of![Marked]()}");

    var map = collections.HashMap![i64, ()]();
    for i <- 0..100 { _ = map.insert(i, ()); }
    _ = map.remove(7);
    println(f"{map.len()} {map.contains(7)} {map.contains(8)}");
    var empties = collections.HashMap![String, Empty]();
    for i <- 0..100 { _ = empties.insert(f"{i}", Empty.{ }); }
    println(empties.len());

    var list = collections.Vec![()]();
    for _ <- 0..100 { list.push(()); }
    var count = 0;
    for _ <- list { count += 1; }
    println(f"{list.len()} {count} {list.pop().is_some()}");
    var queue = collections.Deque![()]();
    for _ <- 0..100 { queue.push_back(()); }
    println(queue.len());

    const marked = Marked.{ mark: (), number: 5 };
    const yes = Answer.Yes(marked.mark);
    println(f"{marked.number} {match yes { Answer.Yes(_) => 1, Answer.No => 0 }}");
    const owned = core.Owned(());
    owned.*;
    look(marked.&, marked.mark.&, [marked.mark][..]);
    const channel = Chan![()](cap: 3);
    for _ <- 0..3 { channel <- (); }
    <-channel;
    const repeated = [(); 4];
    println(repeated.len());
    println("end");
}
