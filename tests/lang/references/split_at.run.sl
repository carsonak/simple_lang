//@ rule: ref.split
// The parts of a slice can be changed side by side, also by two tasks.
import std.collections;
fun fill(part: []mut i64, by: i64) { for i <- 0..part.len() { part[i] += by; } }
fun quick(items: []mut i64) {
    if items.len() < 2 { return; }
    const pivot = items[items.len() - 1];
    var at: usize = 0;
    for i <- 0..items.len() - 1 {
        if items[i] < pivot { const t = items[i]; items[i] = items[at]; items[at] = t; at += 1; }
    }
    const last = items.len() - 1;
    items[last] = items[at];
    items[at] = pivot;
    const (left, right) = items.split_at(at);
    const task = cor quick(left);
    quick(right[1..]);
    wait task;
}
fun main() {
    var a = [1, 2, 3, 4, 5, 6];
    {
        const (left, right) = a[..].split_at(2);
        left[0] = right[0];
        right[0] = left[1];
        const (middle, end) = right.split_at(3);
        middle[1] = end[0];
        left[1] += middle[1];
        println(f"{left.len()} {middle.len()} {end.len()}");
    }
    println(f"{a}");

    var v = collections.Vec.from([1, 1, 1, 1, 1]);
    {
        const (left, right) = v[..].split_at(3);
        const first = cor fill(left, 10);
        const second = cor fill(right, 20);
        wait first;
        wait second;
    }
    println(f"{v[..]}");

    // At the ends, for reading, and of values with nothing in them.
    const text = ["a", "b"];
    const (none, all) = text[..].split_at(0);
    const (whole, rest) = text[..].split_at(text.len());
    println(f"{none.len()} {all} {whole} {rest.len()}");
    const units = [(), (), ()];
    const (one, two) = units[..].split_at(1);
    println(f"{one.len()} {two.len()}");

    var many = [5, 3, 9, 1, 8, 2, 7, 3];
    quick(many[..]);
    println(f"{many}");
    // The place where it is cut is any number.
    var n: u8 = 1;
    n += 1;
    const (few, _more) = many[..].split_at(n);
    println(few.len());
}
