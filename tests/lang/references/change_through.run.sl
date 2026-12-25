//@ rule: ref.change

// A change through an operator such as `op deref_mut` leaves the pointer that it went through as it
// was.
import std.collections;
import std.core;

struct Node { value: i64; next: Option![core.Owned![Node]]; }

fun node(value: i64, next: Option![core.Owned![Node]]) -> Option![core.Owned![Node]] {
    return Option.Some(core.Owned![Node](Node.{ value: value, next: move next }));
}

fun bump(list: *mut Option![core.Owned![Node]]) {
    match list {
        Option.Some(node) => {
            node.value += 1;
            node.value += 1;
            bump(node.next.&mut);
            node.value += 10;
        }
        Option.None => {}
    }
}

struct Table { rows: collections.Vec![collections.Vec![i64]]; }

fun fill(all: *mut Table) {
    const rows = all.rows.&mut;
    rows[0][0] = 5;
    rows[0][1] += 6;
    rows[1][0] = rows[0][0] + rows[0][1];
    rows.push(collections.Vec.from([1]));
    rows[2][0] += 1;
}

fun main() {
    var list = node(1, node(2, Option.None));
    bump(list.&mut);
    if const Option.Some(first) = list.& {
        if const Option.Some(second) = first.next.& { println(f"{first.value} {second.value}"); }
    }
    var table = Table.{ rows: collections.Vec.from([collections.Vec.from([1, 1]), collections.Vec.from([1])]) };
    fill(table.&mut);
    println(f"{table.rows[0][0]} {table.rows[0][1]} {table.rows[1][0]} {table.rows[2][0]}");
}
