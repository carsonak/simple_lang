//@ rule: number.methods
fun rem(a: i64, b: i64) -> i64 { return a % b; }
fun hash(s: []u8) -> u64 {
    var h: u64 = 14695981039346656037;
    for b <- s { h = (h ^ (b as u64)).wrapping_mul(1099511628211); }
    return h;
}
fun main() {
    const least: i64 = -9223372036854775807 - 1;
    const most: i128 = 170141183460469231731687303715884105727;
    const wide: u200 = 1 << 199;
    const p = least.&;
    println(f"{rem(least, -1)} {least.wrapping_neg()} {least.wrapping_sub(1)} {least.wrapping_mul(-1)}");
    println(f"{least.checked_div(-1).is_none()} {p.checked_sub(1).is_none()} {p.wrapping_add(1)}");
    println(f"{most.checked_mul(2).is_none()} {most.wrapping_add(1) < 0} {wide.checked_add(wide).is_none()} {wide.checked_mul(1).is_some()}");
    println(f"{most.checked_as![i64]().is_none()} {least.checked_as![i128]().is_some()} {hash("slang".as_bytes())}");
}
