//@ rule: expr.wrap
//@ rule: expr.convert
//@ rule: trap.shift
// Every pair of 8-bit numbers, against the same calculation in 64 bits.
fun shift_left(x: i64, by: i64) -> i64 {
    if by < 0 or by >= 8 { return 0; }
    return x * 2 ** by;
}
fun shift_right(x: i64, by: i64) -> i64 {
    if by < 0 or by >= 8 { if x < 0 { return -1; } return 0; }
    const size = 2 ** by;
    if x < 0 { return (x - size + 1) / size; }
    return x / size;
}
fun signed(a: i64, b: i64) -> i64 {
    const x = a as i8;
    const y = b as i8;
    var wrong = 0;
    if x + y != (a + b) as i8 { wrong += 1; }
    if x - y != (a - b) as i8 { wrong += 1; }
    if x * y != (a * b) as i8 { wrong += 1; }
    if b != 0 {
        if x / y != (a / b) as i8 { wrong += 1; }
        if x % y != (a % b) as i8 { wrong += 1; }
    }
    if (x & y) as i64 != (a & b) { wrong += 1; }
    if (x | y) as i64 != (a | b) { wrong += 1; }
    if (x ^ y) as i64 != (a ^ b) { wrong += 1; }
    if x << y != shift_left(a, b) as i8 { wrong += 1; }
    if (x >> y) as i64 != shift_right(a, b) { wrong += 1; }
    if (x < y) != (a < b) or (x == y) != (a == b) or (x >= y) != (a >= b) { wrong += 1; }
    return wrong;
}
fun unsigned(a: i64, b: i64) -> i64 {
    const x = a as u8;
    const y = b as u8;
    var wrong = 0;
    if x + y != (a + b) as u8 { wrong += 1; }
    if x - y != (a - b) as u8 { wrong += 1; }
    if x * y != (a * b) as u8 { wrong += 1; }
    if b != 0 {
        if (x / y) as i64 != a / b { wrong += 1; }
        if (x % y) as i64 != a % b { wrong += 1; }
    }
    if x << y != shift_left(a, b) as u8 { wrong += 1; }
    if (x >> y) as i64 != shift_right(a, b) { wrong += 1; }
    if (x < y) != (a < b) or (x == y) != (a == b) or (x >= y) != (a >= b) { wrong += 1; }
    return wrong;
}
fun main() {
    var wrong = 0;
    for a <- -128..128 {
        if (-(a as i8)) != (-a) as i8 or (~(a as i8)) as i64 != ~a { wrong += 1; }
        for b <- -128..128 { wrong += signed(a, b) + unsigned(a + 128, b + 128); }
    }
    println(f"{wrong} wrong");
}
