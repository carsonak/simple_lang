//@ rule: type.tuple
// `()` holds nothing, yet arrays and slices of it have a length and elements.
fun count(items: []()) -> usize {
    var n: usize = 0;
    for _ <- items { n += 1; }
    return n;
}
fun main() {
    const none: []() = [];
    const three: [3]() = [(), (), ()];
    println(f"{none.len()} {count(three[..])} {three.len()}");
    const _first: () = three[2];
}
