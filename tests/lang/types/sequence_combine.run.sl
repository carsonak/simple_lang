//@ rule: fun.list
import std.collections;

@[no_dup]
struct Handle {
    id: i64;
}

fun main() {
    // String works without importing std.core.
    var s = String.concat("a", "é", "€", "🚀");
    s.extend("!");
    s.append(String(" ok"));
    println(s);

    // ByteBuf
    const b1: [2]u8 = [0xE2, 0x82];
    const b2: [1]u8 = [0xAC];
    var bb = collections.ByteBuf.concat(b1[..], b2[..]);
    bb.extend("!" as []u8);
    bb.append(collections.ByteBuf.from("?" as []u8));
    println(bb.as_str());

    // Vec and Deque (Dup extend/concat + non-Dup append)
    const a = [1, 2];
    const b = [3, 4];
    var v = collections.Vec.concat(a[..], b[..]);
    v.extend([5][..]);
    println(f"{v}");

    var hv1 = collections.Vec![Handle]();
    var hv2 = collections.Vec![Handle]();
    hv2.push(Handle.{ id: 9 });
    hv1.append(move hv2);
    println(f"{hv1.len()} {hv1[0].id}");

    var d = collections.Deque.concat(a[..], b[..]);
    d.extend([5][..]);
    var d2 = collections.Deque![i64]();
    d2.push_back(6);
    d.append(move d2);
    println(f"{d}");
}
