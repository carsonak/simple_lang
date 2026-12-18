//@ rule: output.buffer
// The text of one call stays together, whichever coroutine prints it.
fun shout(c: str) {
    const text = f"{c}{c}{c}{c}";
    for _i <- 0..20 { println(f"{text}{text}", text); }
}
struct Loud { x: i64; fun fmt(self: *Self, buf: *mut FmtBuf) { println("inner"); buf.write_str(f"{self.x}" as str); } }
fun main() {
    println(f"outer {Loud.{ x: 1 }}");
    const a = cor shout("a"); const b = cor shout("a");
    _ = wait a; _ = wait b;
}
