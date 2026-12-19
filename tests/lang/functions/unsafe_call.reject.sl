//@ rule: unsafe.call
struct Buffer {
    n: i64;

    @[unsafe(call)]
    fun peek(self: *Self) -> i64 { return self.n; }
}

@[unsafe(call)]
fun raw_answer() -> i64 { return 42; }

@[unsafe(maybe)] //~ S0052
fun odd() {}

fun main() {
    const b = Buffer.{ n: 1 };
    println(raw_answer()); //~ S0038
    println(b.peek()); //~ S0038
    const f = raw_answer; //~ S0038
    _ = f;
    odd();
}
