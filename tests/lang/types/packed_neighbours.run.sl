//@ rule: struct.packed
// Writing a field of a packed struct never changes its neighbours, whatever
// value it gets: limits, negatives, wrapped results, and cut-down numbers.
packed struct P { left: u5; a: u3; mid: i3; b: i3; right: u2; }

fun show(p: P) -> str {
    return if p.left == 31 and p.mid == -4 and p.right == 3 { yield "kept"; } else { yield "changed"; };
}

fun main() {
    var p = P.{ left: 31, a: 0, mid: -4, b: 0, right: 3 };
    p.a = 7;
    p.b = 3;
    println(f"{p.a} {p.b} {show(p)}");
    p.b = -4;
    println(f"{p.b} {show(p)}");
    p.a = p.a.wrapping_add(1);
    p.b = p.b.wrapping_sub(1);
    println(f"{p.a} {p.b} {show(p)}");
    const wide: u16 = 0xFFFE;
    p.a = wide as u3;
    println(f"{p.a} {show(p)}");
    p.b = -1;
    p.a = 0;
    println(f"{p.a} {p.b} {show(p)} {p as u16}");
}
