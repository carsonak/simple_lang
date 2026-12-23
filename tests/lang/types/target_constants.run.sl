//@ rule: target.constants
// What it prints must not depend on the system, so it compares.
import std.target;

const LANES: usize = target.VECTOR_BYTES / 4;

struct Counter {
    value: i64;
    apart: [target.CACHE_LINE_BYTES - 8]u8;
}

fun sum(values: []f32) -> f32 {
    var lanes = Simd![f32, LANES]();
    var at: usize = 0;
    for at + LANES <= values.len() {
        lanes += Simd![f32, LANES].load(values, at);
        at += LANES;
    }
    var total = lanes.reduce_add();
    for value <- values[at..] { total += value; }
    return total;
}

@[unsafe]
fun first_byte_of(number: *u32) -> u8 {
    return ptr_read![u8](number as RawPtr);
}

fun main() {
    println(size_of![usize]() * 8 == target.POINTER_BITS);
    println(size_of![*i64]() * 8 == target.POINTER_BITS);
    println(size_of![Counter]() == target.CACHE_LINE_BYTES);
    var values: [100]f32;
    for i <- 0..100 { values[i] = i as f32; }
    println(sum(values[..]));
    const number: u32 = 1;
    println((first_byte_of(number.&) == 1) == target.IS_LITTLE_ENDIAN);
}
