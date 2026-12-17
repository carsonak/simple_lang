//@ rule: method.fixed
struct O {
    x: i64;
    fun drop(self: *mut Self) { self.x = 0; }
    fun fmt(self: *Self, buf: *mut FmtBuf) { buf.write_str("O"); }
    fun repr(self: *Self, b: *mut FmtBuf) { b.write_str("O()"); }
}
struct G![T] { x: T; fun fmt(self: *Self, buf: *mut FmtBuf) { buf.write_str(f"{self.x}" as str); } }
enum E { A, fun fmt(self: *Self, buf: *mut FmtBuf) { buf.write_str("a"); } }
fun main() {
    const o = O.{ x: 1 };
    println(f"{o} {o:r} {G![i64].{ x: 1 }} {E.A}");
}
