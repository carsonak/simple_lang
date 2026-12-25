//@ rule: fmt.container
//@ rule: format.code
// A container of a program prints like those of `std`.
import std.collections;

struct Two![T] {
    first: T;
    second: T;
    fun fmt(self: *Self, buf: *mut FmtBuf) {
        buf.write_str("<");
        buf.write_part(self.first.&);
        buf.write_str("|");
        buf.write_part(self.second.&);
        buf.write_str(">");
    }
    fun repr(self: *Self, buf: *mut FmtBuf) {
        buf.write_str("two![");
        buf.write_str(type_name![T]());
        buf.write_str("](");
        buf.write_code(self.first.&);
        buf.write_str(", ");
        buf.write_code(self.second.&);
        buf.write_str(")");
    }
}

fun two![T](first: T, second: T) -> Two![T] {
    return Two![T].{ first: move first, second: move second };
}

fun main() {
    println(two("a", "b"));
    println(two(two(1, 2), two(3, 4)));
    println(collections.Vec.from([two(String("a"), String("b"))]));
    println(f"{two("a", "b"):r}");
    println(f"{two(String("a"), String("b")):r}");
    println(f"{collections.Vec.from([two(1, 2)]):r}");
}
