//@ rule: syntax.receiver
extern "C" fun close(self: *Self);  //~ P0013
pub fun area(self: *Self) -> i64 { return self.side * self * self.side; }  //~ P0013
fun take(x: i64, self: Self) {}  //~ P0013
struct Square {
    side: i64;
    fun grow(by: i64, self: *mut Self) {}  //~ P0013
}
enum Light { Red, Green, fun is_red(self: *Self, self: *Self) -> bool { return true; } }  //~ P0013
interface Shape { fun area(scale: i64, self: *Self) -> i64; }  //~ P0013
fun Square.scale(by: i64, self: *Self) {}  //~ P0013
fun main() {
    const f = fun(self: *Self) -> i64 { return 1; };  //~ P0013
}
