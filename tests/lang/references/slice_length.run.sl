//@ rule: ref.change
// Asking a `[]mut T` for its length does not use what it lends.
fun last(items: []mut i64) -> i64 { return items[items.len() - 1]; }
fun shift(items: []mut i64) {
    items[items.len() - 1] = items[0];
    const tail = items[items.len() - 2..items.len()];
    tail[tail.len() - 2] += items.len() as i64;
}
fun main() {
    var a = [1, 2, 3];
    println(last(a[..]));
    shift(a[..]);
    println(f"{a}");
}
