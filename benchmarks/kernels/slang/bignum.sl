import std.env;
import std.io;

/// Big numbers: pi by the Chudnovsky series (bigint, bigfloat), a harmonic sum
/// (bigrat), and a modular power (bigint).

/// One part of the series, from binary splitting.
struct SplitTerm {
    p: bigint;
    q: bigint;
    t: bigint;
}

fun binary_split(a: i64, b: i64) -> SplitTerm {
    if b - a == 1 {
        if a == 0 {
            return SplitTerm.{ p: 1, q: 1, t: 13591409 };
        }
        const k = a as bigint;
        const p = (6 * k - 5) * (2 * k - 1) * (6 * k - 1);
        const q = k * k * k * 10939058860032000;
        var t = p * (13591409 + 545140134 * k);
        if a % 2 == 1 {
            t = -t;
        }
        return SplitTerm.{ p: p, q: q, t: t };
    }

    const mid = (a + b) / 2;
    const left = binary_split(a, mid);
    const right = binary_split(mid, b);
    return SplitTerm.{
        p: left.p * right.p,
        q: left.q * right.q,
        t: left.t * right.q + left.p * right.t,
    };
}

fun mod_pow(base: bigint, exp: bigint, mod_n: bigint) -> bigint {
    var result: bigint = 1;
    var b = base % mod_n;
    var e = exp;
    for e > 0 {
        if e % 2 == 1 {
            result = (result * b) % mod_n;
        }
        e = e >> 1;
        b = (b * b) % mod_n;
    }
    return result;
}

fun main() -> Result![(), io.IoError] {
    // Each term of the series gives about 14 digits of pi.
    const terms = i64.from_str(env.arg(1).unwrap_or("20000")).unwrap_or(20000);
    const prec_digits = terms * 14;

    // 1. Chudnovsky pi via binary splitting + bigfloat
    const split = binary_split(0, terms);
    const scale = bigfloat.from_i64(426880, prec_digits) * bigfloat.from_i64(10005, prec_digits).sqrt();
    const pi_approx = (scale * bigfloat.from_bigint(split.q, prec_digits)) / bigfloat.from_bigint(split.t, prec_digits);

    // 2. Exact rational harmonic partial sum (bigrat)
    var harmonic: bigrat = 0;
    const last = if terms > 100 { yield terms / 10; } else { yield 10; };
    for var k: i64 = 1; k <= last; k += 1 {
        harmonic = harmonic + bigrat.from_i64(1, k);
    }

    // 3. Large modular exponentiation (bigint)
    const big_p = (1 as bigint << 521) - 1;
    const mp = mod_pow(65537, (1 as bigint << 256) + 17, big_p);

    println(f"bignum terms={terms} pi_head={pi_approx:.18f} harmonic_num_bits={harmonic.num().bit_len()} mp_mod={mp % 1_000_000_007}");
    return Result.Ok(());
}
