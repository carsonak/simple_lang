//@ rule: syntax.receiver
extern "C" fun close(fd: i32);
struct Square {
    side: i64;
    fun unit() -> Self { return Square.{ side: 1 }; }
    fun area(self: *Self) -> i64 { return self.side * self.side; }
    fun grow(self: *mut Self, by: i64) { self.side += by; }
    fun into_side(self: Self) -> i64 { return self.side; }
}
enum Light { Red, Green, fun is_red(self: *Self) -> bool { return true; } }
interface Shape { fun area(self: *Self) -> i64; }
fun Square.scale(self: *Self, by: i64) -> i64 {
    const area = self.area();
    const f = fun[area](x: i64) -> i64 { return area * x; };
    return f(by);
}
