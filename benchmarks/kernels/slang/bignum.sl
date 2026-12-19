import std.core;
import std.env;
import std.io;

/// Binary-splitting integer series term for Chudnovsky-style pi & factorial benchmark.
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
    const args = env.args();
    const terms = if args.len() > 1 { yield i64.parse(args[1]).unwrap_or(150); } else { yield 150; };
    const prec_digits = if args.len() > 2 { yield i64.parse(args[2]).unwrap_or(2000); } else { yield 2000; };

    // 1. Chudnovsky pi via binary splitting + bigfloat
    const split = binary_split(0, terms);
    const scale = bigfloat.from_i64(426880, prec_digits) * bigfloat.from_i64(10005, prec_digits).sqrt();
    const pi_approx = (scale * bigfloat.from_bigint(split.q, prec_digits)) / bigfloat.from_bigint(split.t, prec_digits);

    // 2. Exact rational harmonic partial sum (bigrat)
    var harmonic: bigrat = 0;
    for var k: i64 = 1; k <= 80; k += 1 {
        harmonic = harmonic + bigrat.from_i64(1, k);
    }

    // 3. Large modular exponentiation (bigint)
    const big_p = (1 as bigint << 521) - 1;
    const mp = mod_pow(65537, (1 as bigint << 256) + 17, big_p);

    println(f"bench_bignum terms={terms} pi_head={pi_approx:.18f} harmonic_num_bits={harmonic.num().bit_len()} mp_mod={mp % 1_000_000_007}");
    return Result.Ok(());
}
