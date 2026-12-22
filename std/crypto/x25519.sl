/// @file std/crypto/x25519.sl
/// @brief Curve25519 GF(2^255 - 19) field arithmetic and X25519 key exchange (RFC 7748).

const FE_MASK51: u64 = 0x7ffffffffffff;

/// 5-limb radix-2^51 element of GF(2^255 - 19).
pub struct Fe {
    limbs: [5]u64;

    pub fun zero() -> Fe {
        return Fe.{ limbs: [0, 0, 0, 0, 0] };
    }

    pub fun one() -> Fe {
        return Fe.{ limbs: [1, 0, 0, 0, 0] };
    }
}

fun fe_carry(h: Fe) -> Fe {
    var l0 = h.limbs[0];
    var l1 = h.limbs[1];
    var l2 = h.limbs[2];
    var l3 = h.limbs[3];
    var l4 = h.limbs[4];

    var c = l0 >> 51; l0 &= FE_MASK51; l1 += c;
    c = l1 >> 51; l1 &= FE_MASK51; l2 += c;
    c = l2 >> 51; l2 &= FE_MASK51; l3 += c;
    c = l3 >> 51; l3 &= FE_MASK51; l4 += c;
    c = l4 >> 51; l4 &= FE_MASK51; l0 += c * 19;
    c = l0 >> 51; l0 &= FE_MASK51; l1 += c;

    return Fe.{ limbs: [l0, l1, l2, l3, l4] };
}

fun fe_add(a: Fe, b: Fe) -> Fe {
    return Fe.{
        limbs: [
            a.limbs[0] + b.limbs[0],
            a.limbs[1] + b.limbs[1],
            a.limbs[2] + b.limbs[2],
            a.limbs[3] + b.limbs[3],
            a.limbs[4] + b.limbs[4],
        ],
    };
}

fun fe_sub(a: Fe, b: Fe) -> Fe {
    // Add 4*p so limbs stay non-negative for inputs < 2^52.
    const p0_4: u64 = 0x1fffffffffffb4;
    const p1_4: u64 = 0x1ffffffffffffc;
    return fe_carry(Fe.{
        limbs: [
            (a.limbs[0] + p0_4) - b.limbs[0],
            (a.limbs[1] + p1_4) - b.limbs[1],
            (a.limbs[2] + p1_4) - b.limbs[2],
            (a.limbs[3] + p1_4) - b.limbs[3],
            (a.limbs[4] + p1_4) - b.limbs[4],
        ],
    });
}

fun fe_mul(a: Fe, b: Fe) -> Fe {
    const a0 = a.limbs[0] as u128;
    const a1 = a.limbs[1] as u128;
    const a2 = a.limbs[2] as u128;
    const a3 = a.limbs[3] as u128;
    const a4 = a.limbs[4] as u128;

    const b0 = b.limbs[0] as u128;
    const b1 = b.limbs[1] as u128;
    const b2 = b.limbs[2] as u128;
    const b3 = b.limbs[3] as u128;
    const b4 = b.limbs[4] as u128;

    const b1_19 = b1 * 19;
    const b2_19 = b2 * 19;
    const b3_19 = b3 * 19;
    const b4_19 = b4 * 19;

    var t0 = a0 * b0 + a1 * b4_19 + a2 * b3_19 + a3 * b2_19 + a4 * b1_19;
    var t1 = a0 * b1 + a1 * b0 + a2 * b4_19 + a3 * b3_19 + a4 * b2_19;
    var t2 = a0 * b2 + a1 * b1 + a2 * b0 + a3 * b4_19 + a4 * b3_19;
    var t3 = a0 * b3 + a1 * b2 + a2 * b1 + a3 * b0 + a4 * b4_19;
    var t4 = a0 * b4 + a1 * b3 + a2 * b2 + a3 * b1 + a4 * b0;

    const m: u128 = FE_MASK51 as u128;
    var c = t0 >> 51; var l0 = (t0 & m) as u64;
    t1 += c; c = t1 >> 51; var l1 = (t1 & m) as u64;
    t2 += c; c = t2 >> 51; var l2 = (t2 & m) as u64;
    t3 += c; c = t3 >> 51; var l3 = (t3 & m) as u64;
    t4 += c; c = t4 >> 51; var l4 = (t4 & m) as u64;

    var r0 = (l0 as u128) + c * 19;
    c = r0 >> 51; l0 = (r0 & m) as u64;
    l1 += c as u64;

    return Fe.{ limbs: [l0, l1, l2, l3, l4] };
}

fun fe_mul_small(a: Fe, s: u64) -> Fe {
    const ss = s as u128;
    const m: u128 = FE_MASK51 as u128;
    var t0 = (a.limbs[0] as u128) * ss;
    var c = t0 >> 51; var l0 = (t0 & m) as u64;
    var t1 = (a.limbs[1] as u128) * ss + c; c = t1 >> 51; var l1 = (t1 & m) as u64;
    var t2 = (a.limbs[2] as u128) * ss + c; c = t2 >> 51; var l2 = (t2 & m) as u64;
    var t3 = (a.limbs[3] as u128) * ss + c; c = t3 >> 51; var l3 = (t3 & m) as u64;
    var t4 = (a.limbs[4] as u128) * ss + c; c = t4 >> 51; var l4 = (t4 & m) as u64;
    var r0 = (l0 as u128) + c * 19;
    c = r0 >> 51; l0 = (r0 & m) as u64;
    l1 += c as u64;
    return Fe.{ limbs: [l0, l1, l2, l3, l4] };
}

fun fe_sq(a: Fe) -> Fe {
    return fe_mul(a, a);
}

fun fe_sq_n(a: Fe, n: i64) -> Fe {
    var r = a;
    for _ <- 0..n {
        r = fe_sq(r);
    }
    return r;
}

/// Computes `z^(2^252 - 3)` in GF(2^255 - 19).
fun fe_pow22523(z: Fe) -> Fe {
    const t0 = fe_sq(z);
    const t1 = fe_sq_n(t0, 2);
    const t2 = fe_mul(z, t1);
    const t3 = fe_mul(t0, t2);
    const t4 = fe_sq(t3);
    const t5 = fe_mul(t2, t4);
    const t6 = fe_sq_n(t5, 5);
    const t7 = fe_mul(t6, t5);
    const t8 = fe_sq_n(t7, 10);
    const t9 = fe_mul(t8, t7);
    const t10 = fe_sq_n(t9, 20);
    const t11 = fe_mul(t10, t9);
    const t12 = fe_sq_n(t11, 10);
    const t13 = fe_mul(t12, t7);
    const t14 = fe_sq_n(t13, 50);
    const t15 = fe_mul(t14, t13);
    const t16 = fe_sq_n(t15, 100);
    const t17 = fe_mul(t16, t15);
    const t18 = fe_sq_n(t17, 50);
    const t19 = fe_mul(t18, t13);
    const t20 = fe_sq_n(t19, 2);
    return fe_mul(t20, z);
}

/// Computes `z^(p - 2) = z^(2^255 - 21)` in GF(2^255 - 19).
fun fe_invert(z: Fe) -> Fe {
    const t0 = fe_sq(z);
    const t1 = fe_sq_n(t0, 2);
    const t2 = fe_mul(z, t1);
    const t3 = fe_mul(t0, t2);
    const t4 = fe_sq(t3);
    const t5 = fe_mul(t2, t4);
    const t6 = fe_sq_n(t5, 5);
    const t7 = fe_mul(t6, t5);
    const t8 = fe_sq_n(t7, 10);
    const t9 = fe_mul(t8, t7);
    const t10 = fe_sq_n(t9, 20);
    const t11 = fe_mul(t10, t9);
    const t12 = fe_sq_n(t11, 10);
    const t13 = fe_mul(t12, t7);
    const t14 = fe_sq_n(t13, 50);
    const t15 = fe_mul(t14, t13);
    const t16 = fe_sq_n(t15, 100);
    const t17 = fe_mul(t16, t15);
    const t18 = fe_sq_n(t17, 50);
    const t19 = fe_mul(t18, t13);
    const t20 = fe_sq_n(t19, 5);
    return fe_mul(t20, t3);
}

/// Constant-time conditional swap of `a` and `b` when `swap == 1`.
@[unsafe]
pub fun fe_ct_swap(a: *mut Fe, b: *mut Fe, swap: u64) {
    const mask = (0 as u64).wrapping_sub(ct_barrier_u64(swap & 1));
    for i <- 0..5 {
        const t = mask & (a.limbs[i] ^ b.limbs[i]);
        a.limbs[i] ^= t;
        b.limbs[i] ^= t;
    }
}

/// Loads 32 little-endian bytes into `Fe` (clearing bit 255).
fun fe_from_bytes(s: []u8, _mask_top: bool) -> Fe {
    const t0 = load_le_u64(s, 0);
    const t1 = load_le_u64(s, 6) >> 3;
    const t2 = load_le_u64(s, 12) >> 6;
    const t3 = load_le_u64(s, 19) >> 1;
    const t4 = load_le_u64(s, 24) >> 12;
    return Fe.{
        limbs: [
            t0 & FE_MASK51,
            t1 & FE_MASK51,
            t2 & FE_MASK51,
            t3 & FE_MASK51,
            t4 & FE_MASK51,
        ],
    };
}

/// Canonically reduces `h` mod `2^255 - 19` in constant time and serializes to 32 LE bytes.
fun fe_to_bytes(h_in: Fe) -> [32]u8 {
    var h = fe_carry(fe_carry(h_in));
    var l0 = h.limbs[0];
    var l1 = h.limbs[1];
    var l2 = h.limbs[2];
    var l3 = h.limbs[3];
    var l4 = h.limbs[4];

    var q = (l0 + 19) >> 51;
    q = (l1 + q) >> 51;
    q = (l2 + q) >> 51;
    q = (l3 + q) >> 51;
    q = (l4 + q) >> 51;

    l0 += 19 * q;
    var c = l0 >> 51; l0 &= FE_MASK51;
    l1 += c; c = l1 >> 51; l1 &= FE_MASK51;
    l2 += c; c = l2 >> 51; l2 &= FE_MASK51;
    l3 += c; c = l3 >> 51; l3 &= FE_MASK51;
    l4 += c; l4 &= FE_MASK51;

    var out: [32]u8 = [0; 32];
    store_le_u64(out[..], 0, l0 | (l1 << 51));
    store_le_u64(out[..], 8, (l1 >> 13) | (l2 << 38));
    store_le_u64(out[..], 16, (l2 >> 26) | (l3 << 25));
    store_le_u64(out[..], 24, (l3 >> 39) | (l4 << 12));
    return out;
}

/// Computes the X25519 Diffie-Hellman shared secret `scalar * u_coord` (RFC 7748).
@[unsafe]
pub fun x25519(scalar: [32]u8, u_coord: [32]u8) -> [32]u8 {
    var k = scalar;
    k[0] &= 248;
    k[31] &= 127;
    k[31] |= 64;

    const x1 = fe_from_bytes(u_coord[..], true);
    var x2 = Fe.one();
    var z2 = Fe.zero();
    var x3 = x1;
    var z3 = Fe.one();
    var swap: u64 = 0;

    var t: i64 = 254;
    for t >= 0 {
        const kt = ((k[(t / 8) as usize] >> (t % 8) as u8) & 1) as u64;
        swap ^= kt;
        fe_ct_swap(x2.&mut, x3.&mut, swap);
        fe_ct_swap(z2.&mut, z3.&mut, swap);
        swap = kt;

        const a = fe_add(x2, z2);
        const aa = fe_sq(a);
        const b = fe_sub(x2, z2);
        const bb = fe_sq(b);
        const e = fe_sub(aa, bb);
        const c = fe_add(x3, z3);
        const d = fe_sub(x3, z3);
        const da = fe_mul(d, a);
        const cb = fe_mul(c, b);

        x3 = fe_sq(fe_add(da, cb));
        z3 = fe_mul(x1, fe_sq(fe_sub(da, cb)));
        x2 = fe_mul(aa, bb);
        z2 = fe_mul(e, fe_add(aa, fe_mul_small(e, 121665)));

        t -= 1;
    }

    fe_ct_swap(x2.&mut, x3.&mut, swap);
    fe_ct_swap(z2.&mut, z3.&mut, swap);
    return fe_to_bytes(fe_mul(x2, fe_invert(z2)));
}

/// Computes the X25519 public key for `scalar` using the Curve25519 basepoint (`u = 9`).
pub fun x25519_base(scalar: [32]u8) -> [32]u8 {
    var base: [32]u8 = [0; 32];
    base[0] = 9;
    return x25519(scalar, base);
}

/// Slice-taking X25519 returning `Err(CryptoError.InvalidLength)` if either slice is not 32 bytes.
pub fun x25519_slices(scalar: []u8, u_coord: []u8) -> Result![[32]u8, CryptoError] {
    if scalar.len() != 32 or u_coord.len() != 32 {
        return Result.Err(CryptoError.InvalidLength);
    }
    var k: [32]u8 = [0; 32];
    var u: [32]u8 = [0; 32];
    for i <- 0..32 {
        k[i] = scalar[i];
        u[i] = u_coord[i];
    }
    return Result.Ok(x25519(k, u));
}
