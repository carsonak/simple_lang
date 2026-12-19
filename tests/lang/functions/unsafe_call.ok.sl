//@ rule: unsafe.call
struct Buffer {
    n: i64;

    /// May only be called where the caller vouches for it.
    @[unsafe(call)]
    fun peek(self: *Self) -> i64 { return self.n; }
}

@[unsafe(call)]
fun raw_answer() -> i64 { return 42; }

@[unsafe]
fun vouched(b: *Buffer) -> i64 {
    return raw_answer() + b.peek();
}

fun main() {
    const b = Buffer.{ n: 1 };
    println(vouched(b.&));
}
