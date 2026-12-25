//@ rule: ref.change

// The twin of change_through.run.sl: what a change may have moved or replaced cannot be used.
import std.collections;
import std.core;

struct Node { value: i64; next: Option![core.Owned![Node]]; }

fun replaced(list: *mut Option![core.Owned![Node]]) {
    match list {
        Option.Some(node) => {
            const value = node.value.&;
            node.value += 1;
            println(value.*); //~ S0042
        }
        Option.None => {}
    }
}

fun gone(list: *mut Option![core.Owned![Node]]) {
    match list {
        Option.Some(node) => {
            list.* = Option.None;
            node.value += 1; //~ S0042
        }
        Option.None => {}
    }
}

fun grown(rows: *mut collections.Vec![collections.Vec![i64]]) {
    const first = rows[0].&;
    rows.push(collections.Vec![i64]());
    println(first.len()); //~ S0042
}

fun main() {
    var list: Option![core.Owned![Node]] = Option.None;
    replaced(list.&mut);
    gone(list.&mut);
    var rows = collections.Vec.from([collections.Vec.from([1])]);
    grown(rows.&mut);
}
