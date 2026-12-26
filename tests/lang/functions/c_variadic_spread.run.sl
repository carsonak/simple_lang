//@ rule: fun.c_variadic
// Tuples and fixed-size arrays unpack at compile time into `extern "C"` varargs,
// with single evaluation of the spread expression and C default argument promotions.
extern "C" fun snprintf(buffer: RawPtr, size: usize, format: RawPtr, ...) -> i32;

struct Text {
    bytes: [96]u8;

    @[unsafe]
    fun show(self: *Self, length: i32) {
        println(str_from_raw(self.bytes.& as RawPtr, length as i64));
    }
}

@[unsafe]
fun c_text(text: str) -> RawPtr { return str_ptr(text); }

fun make_pair(calls: *mut i64) -> (i8, f32) {
    calls.* += 1;
    return (-7 as i8, 2.5 as f32);
}

fun step(log: *mut i64, digit: i64) -> i32 {
    log.* = log.* * 10 + digit;
    return digit as i32;
}

fun make_ordered_pair(log: *mut i64) -> (i32, i32) {
    log.* = log.* * 10 + 2;
    return (20 as i32, 30 as i32);
}

fun make_unit(calls: *mut i64) {
    calls.* += 1;
}

@[unsafe]
fun main() {
    var out = Text.{ bytes: [0; 96] };
    const at = out.bytes.&mut as RawPtr;

    // Tuple spread with C default promotions (i8 -> int, u8 -> int, bool -> int, f32 -> double)
    const tup = (-5 as i8, 250 as u8, true, 0.5 as f32);
    out.show(snprintf(at, 96, c_text("%d %u %d %.2f\0"), ...tup));

    // Fixed-size array spread
    const arr: [3]i32 = [10, 20, 30];
    out.show(snprintf(at, 96, c_text("%d-%d-%d\0"), ...arr));

    // Mixed fixed args, multiple spreads, and normal varargs
    const pair = (2 as i32, 3 as i32);
    const nums: [2]i32 = [4, 5];
    out.show(snprintf(at, 96, c_text("%d %d %d %d %d %d\0"), 1 as i32, ...pair, ...nums, 6 as i32));

    // Single evaluation of non-trivial spread expression
    var calls: i64 = 0;
    out.show(snprintf(at, 96, c_text("%d %.1f\0"), ...make_pair(calls.&mut)));
    println(f"calls={calls}");

    // Strict left-to-right evaluation order across mixed args and spread
    var order: i64 = 0;
    out.show(snprintf(at, 96, c_text("%d %d %d %d\0"),
        step(order.&mut, 1), ...make_ordered_pair(order.&mut), step(order.&mut, 3)));
    println(f"order={order}");

    // Empty tuple () and empty array [0]i32 still evaluate side effects once and unpack 0 args
    var empty_calls: i64 = 0;
    const zero_arr: [0]i32 = [];
    out.show(snprintf(at, 96, c_text("empty\0"), ...make_unit(empty_calls.&mut), ...zero_arr));
    println(f"empty_calls={empty_calls}");
}
