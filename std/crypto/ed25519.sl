/// @file std/crypto/ed25519.sl
/// @brief Ed25519 digital signatures (RFC 8032) over Curve25519.

/// Extended twisted Edwards point `(X, Y, Z, T)` with `x = X/Z`, `y = Y/Z`, `x*y = T/Z`.
struct EdPoint {
    x: Fe;
    y: Fe;
    z: Fe;
    t: Fe;
}

fun ed_neutral() -> EdPoint {
    return EdPoint.{ x: Fe.zero(), y: Fe.one(), z: Fe.one(), t: Fe.zero() };
}

fun fe_from_u64(v: u64) -> Fe {
    return Fe.{ limbs: [v & FE_MASK51, v >> 51, 0, 0, 0] };
}

/// Curve constant `d = -121665 / 121666 mod p`.
fun ed_d() -> Fe {
    const neg_121665 = fe_sub(Fe.zero(), fe_from_u64(121665));
    return fe_mul(neg_121665, fe_invert(fe_from_u64(121666)));
}

/// `sqrt(-1) mod p = 2^((p - 1) / 4) mod p`.
fun ed_sqrt_m1() -> Fe {
    const sqrt_m1_le: [32]u8 = [
        0xb0, 0xa0, 0x0e, 0x4a, 0x27, 0x1b, 0xee, 0xc4,
        0x78, 0xe4, 0x2f, 0xad, 0x06, 0x18, 0x43, 0x2f,
        0xa7, 0xd7, 0xfb, 0x3d, 0x99, 0x00, 0x4d, 0x2b,
        0x0b, 0xdf, 0xc1, 0x4f, 0x80, 0x24, 0x83, 0x2b,
    ];
    return fe_from_bytes(sqrt_m1_le[..], false);
}

/// RFC 8032 basepoint `B` with `y = 4/5 mod p` and positive (even) `x`.
fun ed_basepoint() -> EdPoint {
    const y = fe_mul(fe_from_u64(4), fe_invert(fe_from_u64(5)));
    const y2 = fe_sq(y);
    const u = fe_sub(y2, Fe.one());
    const v = fe_add(fe_mul(ed_d(), y2), Fe.one());
    const v3 = fe_mul(fe_sq(v), v);
    const v7 = fe_mul(fe_sq(v3), v);
    var x = fe_mul(fe_mul(u, v3), fe_pow22523(fe_mul(u, v7)));
    const vx2 = fe_to_bytes(fe_mul(v, fe_sq(x)));
    const u_bytes = fe_to_bytes(u);
    if not bytes_equal_32(vx2, u_bytes) {
        x = fe_mul(x, ed_sqrt_m1());
    }
    const xb = fe_to_bytes(x);
    if (xb[0] & 1) != 0 {
        x = fe_sub(Fe.zero(), x);
    }
    return EdPoint.{ x: x, y: y, z: Fe.one(), t: fe_mul(x, y) };
}

fun bytes_equal_32(a: [32]u8, b: [32]u8) -> bool {
    var diff: u8 = 0;
    for i <- 0..32 {
        diff |= a[i] ^ b[i];
    }
    return diff == 0;
}

fun ed_point_add(p: EdPoint, q: EdPoint, d2: Fe) -> EdPoint {
    const a = fe_mul(fe_sub(p.y, p.x), fe_sub(q.y, q.x));
    const b = fe_mul(fe_add(p.y, p.x), fe_add(q.y, q.x));
    const c = fe_mul(fe_mul(p.t, q.t), d2);
    const dd = fe_mul(fe_add(p.z, p.z), q.z);
    const e = fe_sub(b, a);
    const f = fe_sub(dd, c);
    const g = fe_add(dd, c);
    const h = fe_add(b, a);
    return EdPoint.{
        x: fe_mul(e, f),
        y: fe_mul(g, h),
        z: fe_mul(f, g),
        t: fe_mul(e, h),
    };
}

fun ed_point_double(p: EdPoint) -> EdPoint {
    const a = fe_sq(p.x);
    const b = fe_sq(p.y);
    const c = fe_sq(p.z);
    const c2 = fe_add(c, c);
    const d = fe_sub(Fe.zero(), a);
    const xpy = fe_add(p.x, p.y);
    const e = fe_sub(fe_sub(fe_sq(xpy), a), b);
    const g = fe_add(d, b);
    const f = fe_sub(g, c2);
    const h = fe_sub(d, b);
    return EdPoint.{
        x: fe_mul(e, f),
        y: fe_mul(g, h),
        z: fe_mul(f, g),
        t: fe_mul(e, h),
    };
}

@[unsafe]
fun fe_ct_select(choice: u64, a: Fe, b: Fe) -> Fe {
    return Fe.{
        limbs: [
            ct_select_u64(choice, a.limbs[0], b.limbs[0]),
            ct_select_u64(choice, a.limbs[1], b.limbs[1]),
            ct_select_u64(choice, a.limbs[2], b.limbs[2]),
            ct_select_u64(choice, a.limbs[3], b.limbs[3]),
            ct_select_u64(choice, a.limbs[4], b.limbs[4]),
        ],
    };
}

@[unsafe]
fun ed_ct_select(choice: u64, a: EdPoint, b: EdPoint) -> EdPoint {
    return EdPoint.{
        x: fe_ct_select(choice, a.x, b.x),
        y: fe_ct_select(choice, a.y, b.y),
        z: fe_ct_select(choice, a.z, b.z),
        t: fe_ct_select(choice, a.t, b.t),
    };
}

/// Constant-time scalar multiplication `s * p`.
@[unsafe]
fun ed_scalar_mul(p: EdPoint, s: [32]u8) -> EdPoint {
    const d = ed_d();
    const d2 = fe_add(d, d);
    var acc = ed_neutral();
    var i: i64 = 255;
    for i >= 0 {
        acc = ed_point_double(acc);
        const added = ed_point_add(acc, p, d2);
        const bit = ((s[(i / 8) as usize] >> (i % 8) as u8) & 1) as u64;
        acc = ed_ct_select(bit, added, acc);
        i -= 1;
    }
    return acc;
}

fun ed_point_encode(p: EdPoint) -> [32]u8 {
    const zi = fe_invert(p.z);
    const x = fe_mul(p.x, zi);
    const y = fe_mul(p.y, zi);
    var out = fe_to_bytes(y);
    const xb = fe_to_bytes(x);
    out[31] |= (xb[0] & 1) << 7;
    return out;
}

fun ed_point_decode(bytes: [32]u8) -> Result![EdPoint, CryptoError] {
    const sign = (bytes[31] >> 7) & 1;
    var y_bytes = bytes;
    y_bytes[31] &= 0x7f;

    const y = fe_from_bytes(y_bytes[..], true);
    if not bytes_equal_32(fe_to_bytes(y), y_bytes) {
        return Result.Err(CryptoError.InvalidEncoding);
    }

    const y2 = fe_sq(y);
    const u = fe_sub(y2, Fe.one());
    const v = fe_add(fe_mul(ed_d(), y2), Fe.one());
    const v3 = fe_mul(fe_sq(v), v);
    const v7 = fe_mul(fe_sq(v3), v);

    var x = fe_mul(fe_mul(u, v3), fe_pow22523(fe_mul(u, v7)));
    const vx2 = fe_to_bytes(fe_mul(v, fe_sq(x)));
    const u_bytes = fe_to_bytes(u);
    const neg_u_bytes = fe_to_bytes(fe_sub(Fe.zero(), u));

    if not bytes_equal_32(vx2, u_bytes) {
        if bytes_equal_32(vx2, neg_u_bytes) {
            x = fe_mul(x, ed_sqrt_m1());
        } else {
            return Result.Err(CryptoError.InvalidEncoding);
        }
    }

    const xb = fe_to_bytes(x);
    var is_zero: u8 = 0;
    for i <- 0..32 {
        is_zero |= xb[i];
    }
    if is_zero == 0 and sign == 1 {
        return Result.Err(CryptoError.InvalidEncoding);
    }
    if (xb[0] & 1) != sign {
        x = fe_sub(Fe.zero(), x);
    }
    return Result.Ok(EdPoint.{ x: x, y: y, z: Fe.one(), t: fe_mul(x, y) });
}

/// Group order `L = 2^252 + 27742317777372353535851937790883648493`.
fun ed_order_l() -> u512 {
    const low: u128 = 27742317777372353535851937790883648493 as u128;
    return ((1 as u512) << 252) | (low as u512);
}

fun u512_from_le(s: []u8) -> u512 {
    var r: u512 = 0;
    var i = s.len();
    for i > 0 {
        i -= 1;
        r = (r << 8) | (s[i] as u512);
    }
    return r;
}

fun u512_to_le32(v: u512) -> [32]u8 {
    var out: [32]u8 = [0; 32];
    var x = v;
    for i <- 0..32 {
        out[i] = x as u8;
        x >>= 8;
    }
    return out;
}

fun sc_reduce(s64: [64]u8) -> [32]u8 {
    const x = u512_from_le(s64[..]);
    return u512_to_le32(x % ed_order_l());
}

fun sc_muladd(a: [32]u8, b: [32]u8, c: [32]u8) -> [32]u8 {
    const xa = u512_from_le(a[..]);
    const xb = u512_from_le(b[..]);
    const xc = u512_from_le(c[..]);
    return u512_to_le32((xa * xb + xc) % ed_order_l());
}

fun sc_is_canonical(s: [32]u8) -> bool {
    return u512_from_le(s[..]) < ed_order_l();
}

/// Derives the 32-byte Ed25519 public key from a 32-byte private seed (RFC 8032).
@[unsafe]
pub fun ed25519_public_key(seed: [32]u8) -> [32]u8 {
    const h = sha512(seed[..]);
    var a: [32]u8 = [0; 32];
    for i <- 0..32 {
        a[i] = h[i];
    }
    a[0] &= 248;
    a[31] &= 127;
    a[31] |= 64;
    const pt = ed_scalar_mul(ed_basepoint(), a);
    return ed_point_encode(pt);
}

/// Signs `msg` with a 32-byte Ed25519 private `seed` (RFC 8032).
@[unsafe]
pub fun ed25519_sign(seed: [32]u8, msg: []u8) -> [64]u8 {
    const h = sha512(seed[..]);
    var a: [32]u8 = [0; 32];
    for i <- 0..32 {
        a[i] = h[i];
    }
    a[0] &= 248;
    a[31] &= 127;
    a[31] |= 64;

    const base = ed_basepoint();
    const pub_key = ed_point_encode(ed_scalar_mul(base, a));

    var r_hasher = Sha512();
    r_hasher.update(h[32..64]);
    r_hasher.update(msg);
    const r = sc_reduce(r_hasher.finalize());
    const r_bytes = ed_point_encode(ed_scalar_mul(base, r));

    var k_hasher = Sha512();
    k_hasher.update(r_bytes[..]);
    k_hasher.update(pub_key[..]);
    k_hasher.update(msg);
    const k = sc_reduce(k_hasher.finalize());

    const s = sc_muladd(k, a, r);
    var sig: [64]u8 = [0; 64];
    for i <- 0..32 {
        sig[i] = r_bytes[i];
        sig[32 + i] = s[i];
    }
    return sig;
}

/// Verifies an Ed25519 `signature` on `msg` under `public_key` (RFC 8032).
/// Rejects non-canonical `S >= L` and invalid point encodings.
@[unsafe]
pub fun ed25519_verify(public_key: [32]u8, msg: []u8, signature: [64]u8) -> Result![(), CryptoError] {
    var r_bytes: [32]u8 = [0; 32];
    var s_bytes: [32]u8 = [0; 32];
    for i <- 0..32 {
        r_bytes[i] = signature[i];
        s_bytes[i] = signature[32 + i];
    }
    if not sc_is_canonical(s_bytes) {
        return Result.Err(CryptoError.InvalidEncoding);
    }
    const a_pt = ed_point_decode(public_key)?;
    const r_pt = ed_point_decode(r_bytes)?;

    var k_hasher = Sha512();
    k_hasher.update(r_bytes[..]);
    k_hasher.update(public_key[..]);
    k_hasher.update(msg);
    const k = sc_reduce(k_hasher.finalize());

    const s_b = ed_scalar_mul(ed_basepoint(), s_bytes);
    const k_a = ed_scalar_mul(a_pt, k);
    const d = ed_d();
    const r_plus_ka = ed_point_add(r_pt, k_a, fe_add(d, d));

    const lhs = ed_point_encode(s_b);
    const rhs = ed_point_encode(r_plus_ka);
    if not ct_eq(lhs[..], rhs[..]) {
        return Result.Err(CryptoError.AuthenticationFailed);
    }
    return Result.Ok(());
}
