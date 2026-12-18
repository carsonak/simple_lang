//@ rule: number.methods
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
// Whether `got` is right for a result that is `want` in 64 bits. Then the
// operator may be used too, which `plain` does.
fun is_i8(got: Option![i8], wrapped: i8, want: i64, plain: fun() -> i8) -> bool {
    const in_range = want >= -128 and want <= 127;
    if wrapped != want as i8 { return false; }
    return match got {
        Option.Some(x) => in_range and x as i64 == want and plain() == x,
        Option.None => not in_range,
    };
}
fun is_u8(got: Option![u8], wrapped: u8, want: i64, plain: fun() -> u8) -> bool {
    const in_range = want >= 0 and want <= 255;
    if wrapped != want as u8 { return false; }
    return match got {
        Option.Some(x) => in_range and x as i64 == want and plain() == x,
        Option.None => not in_range,
    };
}
fun signed(a: i64, b: i64) -> i64 {
    const x = a as i8;
    const y = b as i8;
    var wrong = 0;
    if not is_i8(x.checked_add(y), x.wrapping_add(y), a + b, fun[x, y]() -> i8 { return x + y; }) { wrong += 1; }
    if not is_i8(x.checked_sub(y), x.wrapping_sub(y), a - b, fun[x, y]() -> i8 { return x - y; }) { wrong += 1; }
    if not is_i8(x.checked_mul(y), x.wrapping_mul(y), a * b, fun[x, y]() -> i8 { return x * y; }) { wrong += 1; }
    if b == 0 {
        if x.checked_div(y).is_some() { wrong += 1; }
    } else {
        const all = a / b;
        if not is_i8(x.checked_div(y), all as i8, all, fun[x, y]() -> i8 { return x / y; }) { wrong += 1; }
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
    if not is_u8(x.checked_add(y), x.wrapping_add(y), a + b, fun[x, y]() -> u8 { return x + y; }) { wrong += 1; }
    if not is_u8(x.checked_sub(y), x.wrapping_sub(y), a - b, fun[x, y]() -> u8 { return x - y; }) { wrong += 1; }
    if not is_u8(x.checked_mul(y), x.wrapping_mul(y), a * b, fun[x, y]() -> u8 { return x * y; }) { wrong += 1; }
    if b == 0 {
        if x.checked_div(y).is_some() { wrong += 1; }
    } else {
        const all = a / b;
        if not is_u8(x.checked_div(y), all as u8, all, fun[x, y]() -> u8 { return x / y; }) { wrong += 1; }
        if (x % y) as i64 != a % b { wrong += 1; }
    }
    if x << y != shift_left(a, b) as u8 { wrong += 1; }
    if (x >> y) as i64 != shift_right(a, b) { wrong += 1; }
    if (x < y) != (a < b) or (x == y) != (a == b) or (x >= y) != (a >= b) { wrong += 1; }
    return wrong;
}
// One number: negation, powers, and conversions.
fun single(a: i64) -> i64 {
    const x = a as i8;
    const u = (a + 128) as u8;
    var wrong = 0;
    if not is_i8(x.checked_neg(), x.wrapping_neg(), -a, fun[x]() -> i8 { return -x; }) { wrong += 1; }
    if not is_u8(u.checked_neg(), u.wrapping_neg(), -(a + 128), fun[u]() -> u8 { return -u; }) { wrong += 1; }
    if (~x) as i64 != ~a { wrong += 1; }
    if x ** 0 != 1 or x ** 1 != x { wrong += 1; }
    if a >= -11 and a <= 11 and (x ** 2) as i64 != a * a { wrong += 1; }
    if a >= -5 and a <= 5 and (x ** 3) as i64 != a * a * a { wrong += 1; }
    match x.checked_as![u8]() {
        Option.Some(y) => { if a < 0 or y as i64 != a { wrong += 1; } }
        Option.None => { if a >= 0 { wrong += 1; } }
    }
    match u.checked_as![i8]() {
        Option.Some(y) => { if a + 128 > 127 or y as i64 != a + 128 { wrong += 1; } }
        Option.None => { if a + 128 <= 127 { wrong += 1; } }
    }
    match x.checked_as![i5]() {
        Option.Some(y) => { if a < -16 or a > 15 or y as i64 != a { wrong += 1; } }
        Option.None => { if a >= -16 and a <= 15 { wrong += 1; } }
    }
    if x.checked_as![i200]().unwrap_or(0) as i64 != a { wrong += 1; }
    return wrong;
}
fun main() {
    var wrong = 0;
    for a <- -128..128 {
        wrong += single(a);
        for b <- -128..128 { wrong += signed(a, b) + unsigned(a + 128, b + 128); }
    }
    println(f"{wrong} wrong");
}
