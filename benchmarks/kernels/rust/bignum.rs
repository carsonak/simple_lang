//! Big numbers: pi by the Chudnovsky series, a harmonic sum, and a modular power.
//! num-bigint has no big floats or rationals: pi comes from integers scaled by a
//! power of ten, and the sum keeps its own numerator and denominator.
use num_bigint::{BigInt, BigUint};

fn split(a: i64, b: i64) -> (BigInt, BigInt, BigInt) {
    if b - a == 1 {
        if a == 0 {
            return (BigInt::from(1), BigInt::from(1), BigInt::from(13591409));
        }
        let k = BigInt::from(a);
        let p = (6 * &k - 5) * (2 * &k - 1) * (6 * &k - 1);
        let q = &k * &k * &k * BigInt::from(10939058860032000i64);
        let t: BigInt = &p * (BigInt::from(13591409) + 545140134 * &k);
        return (p, q, if a % 2 == 1 { -t } else { t });
    }
    let mid = (a + b) / 2;
    let (lp, lq, lt) = split(a, mid);
    let (rp, rq, rt) = split(mid, b);
    (&lp * &rp, &lq * &rq, &lt * &rq + &lp * &rt)
}

fn gcd(mut a: BigUint, mut b: BigUint) -> BigUint {
    while b != BigUint::ZERO {
        let r = &a % &b;
        a = b;
        b = r;
    }
    a
}

fn main() {
    let terms: i64 = std::env::args()
        .nth(1)
        .map_or(20000, |t| t.parse().unwrap());
    let digits = (terms * 14) as u32;

    let (_, q, t) = split(0, terms);
    let ten = BigUint::from(10u32);
    let root = (BigUint::from(10005u32) * ten.pow(2 * digits)).sqrt();
    // pi times 10^digits, truncated.
    let scaled = BigInt::from(426880) * BigInt::from(root) * q / t;
    let head: String = scaled.to_string().chars().take(19).collect();
    let pi_head = format!("{}.{}", &head[..1], &head[1..]);

    let last = if terms > 100 { terms / 10 } else { 10 };
    let (mut num, mut den) = (BigUint::from(0u32), BigUint::from(1u32));
    for k in 1..=last as u64 {
        num = num * k + &den;
        den *= k;
        let g = gcd(num.clone(), den.clone());
        num /= &g;
        den /= &g;
    }

    let p = (BigUint::from(1u32) << 521) - 1u32;
    let e = (BigUint::from(1u32) << 256) + 17u32;
    let mp = BigUint::from(65537u32).modpow(&e, &p);

    println!(
        "bignum terms={terms} pi_head={pi_head} harmonic_num_bits={} mp_mod={}",
        num.bits(),
        mp % 1_000_000_007u32
    );
}
