//@ rule: struct.packed
packed struct H { a: u8; b: u32; c: u8; }
struct N { a: u8; b: u32; c: u8; }
fun main() {
    const h = H.{ a: 1, b: 4294967295, c: 3 };
    println(f"{size_of![H]()} {size_of![N]()} {h.a} {h.b} {h.c}");
}
