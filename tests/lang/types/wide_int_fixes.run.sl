//@ rule: type.wide
import std.core;

fun main() {
    // Bare primitive zero constructors
    assert(i64() == 0);
    assert(u256() == 0);
    assert(f64() == 0.0);
    assert(not bool());

    // T.min() and T.max()
    assert(u8.min() == 0 and u8.max() == 255);
    assert(i8.min() == -128 and i8.max() == 127);
    assert(u256.min() == 0);
    assert(u256.max() > (1 as u256 << 255));
    assert(i512.min() < 0 and i512.max() > 0);
    assert(f32.min() < 0.0 and f32.max() > 0.0);
    assert(f64.min() < 0.0 and f64.max() > 0.0);

    // T.from_str above 128 bits
    const p256 = u256.from_str("340282366920938463463374607431768211456");
    assert(p256.is_ok());
    assert(match p256 { Result.Ok(v) => v == ((1 as u256) << 128), Result.Err(_) => false });
    const n256 = i256.from_str("-340282366920938463463374607431768211456");
    assert(n256.is_ok());
    assert(match n256 { Result.Ok(v) => v == -((1 as i256) << 128), Result.Err(_) => false });
    assert(u256.from_str("-1").is_err());

    // Narrowing to u1 / i1 truncates (does not compute x != 0)
    const two: i64 = 2;
    const three: i64 = 3;
    assert((two as u1) == 0);
    assert((three as u1) == 1);
    assert((two as i1) == 0);
    assert((three as i1) == -1);

    // Float to >128-bit int saturates cleanly without crashing LLVM
    const nan = 0.0 / 0.0;
    assert((nan as u256) == 0);
    assert((nan as i256) == 0);
    assert((1e300 as u256) == u256.max());
    assert((-1e300 as i256) == i256.min());
    assert((-5.0 as u256) == 0);
    assert((42.5 as u256) == 42);
    assert((-42.5 as i256) == -42);

    // Wide literal casts fold at compile time
    assert((340282366920938463463374607431768211455 as u128) == u128.max());
    assert((300 as u8) == 44);

    // Wide shifts
    assert(((1 as u256) << 256) == 0);
    assert(((1 as u256) << 200) > 0);

    // Aligned Union![i32, u256]
    const big_val: u256 = (1 as u256) << 200;
    const u: Union![i32, u256] = big_val;
    const matched = match u {
        v: u256 => v == big_val,
        _: i32 => false,
    };
    assert(matched);

    println("ok");
}
