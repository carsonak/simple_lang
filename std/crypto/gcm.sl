/// @file std/crypto/gcm.sl
/// @brief AES-128-GCM AEAD (NIST SP 800-38D): constant-time software GHASH + PCLMULQDQ fast path.

import std.collections;

@[intrinsic("llvm.x86.pclmulqdq")]
fun __pclmulqdq(a: Simd![u64, 2], b: Simd![u64, 2], imm: u8) -> Simd![u64, 2];

/// Constant-time software GF(2^128) multiplication in GCM reflected representation.
@[unsafe]
fun gf128_mul_sw(x: u128, y: u128) -> u128 {
    var z: u128 = 0;
    var v = y;
    const r_hi: u128 = (0xe100000000000000 as u128) << 64;

    for i <- 0..128 {
        const bit = ((x >> ((127 - i) as u128)) & 1) as u64;
        const mask = (0 as u64).wrapping_sub(ct_barrier_u64(bit));
        const mask128 = (mask as u128) | ((mask as u128) << 64);
        z ^= v & mask128;

        const lsb = (v & 1) as u64;
        const rmask = (0 as u64).wrapping_sub(ct_barrier_u64(lsb));
        v >>= 1;
        v ^= ((rmask as u128) << 64) & r_hi;
    }
    return z;
}

/// Hardware PCLMULQDQ GF(2^128) multiplication in GCM reflected representation.
/// Uses Gueron-Kounavis reflected reduction (Intel whitepaper).
@[unsafe]
@[target_feature("pclmul")]
fun gf128_mul_pclmul(x_in: u128, y_in: u128) -> u128 {
    if target_has("sse2") {
        const a = Simd![u64, 2].from_array([x_in as u64, (x_in >> 64) as u64]);
        const b = Simd![u64, 2].from_array([y_in as u64, (y_in >> 64) as u64]);

        const t3 = __pclmulqdq(a, b, 0x00);
        const t4 = __pclmulqdq(a, b, 0x10);
        const t5 = __pclmulqdq(a, b, 0x01);
        const t6 = __pclmulqdq(a, b, 0x11);

        const mid = t4 ^ t5;
        const zero = Simd![u64, 2]();
        const mid_lo = zero.shuffle(mid, [0, 2]); // [0, mid[0]]
        const mid_r = mid.shuffle(zero, [1, 2]);  // [mid[1], 0]

        var lo = t3 ^ mid_lo;
        var hi = t6 ^ mid_r;

        // Shift 256-bit (hi, lo) left by 1 bit for reflected GF(2^128)
        const lo63 = lo.get(1) >> 63;
        const lo_l = (lo.get(0) << 1);
        const lo_h = (lo.get(1) << 1) | (lo.get(0) >> 63);
        const hi_l = (hi.get(0) << 1) | lo63;
        const hi_h = (hi.get(1) << 1) | (hi.get(0) >> 63);

        lo = Simd![u64, 2].from_array([lo_l, lo_h]);
        hi = Simd![u64, 2].from_array([hi_l, hi_h]);

        // First reduction phase on lo
        const poly_hi: u64 = 0xc200000000000000;
        const poly = Simd![u64, 2].from_array([0, poly_hi]);
        const r1 = __pclmulqdq(lo, poly, 0x10);
        const r1_hi = zero.shuffle(r1, [0, 2]); // [0, r1[0]]
        const r1_lo = r1.shuffle(zero, [1, 2]); // [r1[1], 0]
        const s1 = lo ^ r1_hi;

        // Second reduction phase
        const r2 = __pclmulqdq(s1, poly, 0x11);
        const res = hi ^ s1 ^ r1_lo ^ r2;
        return (res.get(0) as u128) | ((res.get(1) as u128) << 64);
    }
    panic("PCLMULQDQ on another processor");
}

@[unsafe]
fun gf128_mul(x: u128, y: u128, use_pclmul: bool) -> u128 {
    if use_pclmul {
        return gf128_mul_pclmul(x, y);
    }
    return gf128_mul_sw(x, y);
}

/// Computes GHASH_H(aad, ct) as a 16-byte big-endian block.
@[unsafe]
fun ghash(h_bytes: [16]u8, aad: []u8, ct: []u8, use_pclmul: bool) -> [16]u8 {
    const h = load_be![u128](h_bytes[..], 0);
    var y: u128 = 0;

    var off: usize = 0;
    for off + 16 <= aad.len() {
        y = gf128_mul(y ^ load_be![u128](aad, off), h, use_pclmul);
        off += 16;
    }
    if off < aad.len() {
        var blk: [16]u8 = [0; 16];
        for i <- 0..(aad.len() - off) {
            blk[i] = aad[off + i];
        }
        y = gf128_mul(y ^ load_be![u128](blk[..], 0), h, use_pclmul);
    }

    off = 0;
    for off + 16 <= ct.len() {
        y = gf128_mul(y ^ load_be![u128](ct, off), h, use_pclmul);
        off += 16;
    }
    if off < ct.len() {
        var blk: [16]u8 = [0; 16];
        for i <- 0..(ct.len() - off) {
            blk[i] = ct[off + i];
        }
        y = gf128_mul(y ^ load_be![u128](blk[..], 0), h, use_pclmul);
    }

    var len_blk: [16]u8 = [0; 16];
    store_be_u64(len_blk[..], 0, (aad.len() as u64).wrapping_mul(8));
    store_be_u64(len_blk[..], 8, (ct.len() as u64).wrapping_mul(8));
    y = gf128_mul(y ^ load_be![u128](len_blk[..], 0), h, use_pclmul);

    var out: [16]u8 = [0; 16];
    store_be![u128](out[..], 0, y);
    return out;
}

/// AES-128-GCM authenticated encryption with associated data (NIST SP 800-38D).
pub struct Aes128Gcm {
    aes: Aes128;
    h: [16]u8;

    /// Initializes AES-128-GCM with a 16-byte key.
    pub fun new(key: []u8) -> Result![Aes128Gcm, CryptoError] {
        const aes = Aes128(key)?;
        const zeros: [16]u8 = [0; 16];
        const h = aes.encrypt_block(zeros[..])?;
        return Result.Ok(Aes128Gcm.{ aes: aes, h: h });
    }
}

fun gcm_ctr_crypt(aes: *Aes128, j0: [16]u8, input: []u8, output: []mut u8, use_sw: bool) -> Result![(), CryptoError] {
    var ctr = load_be_u32(j0[..], 12).wrapping_add(1);
    var cb: [16]u8 = j0;
    var off: usize = 0;
    for off < input.len() {
        store_be_u32(cb[..], 12, ctr);
        ctr = ctr.wrapping_add(1);
        const ks = if use_sw {
            yield aes.encrypt_block_bitsliced(cb[..])?;
        } else {
            yield aes.encrypt_block(cb[..])?;
        };
        const rem = input.len() - off;
        const take = if rem < 16 { yield rem; } else { yield 16; };
        for i <- 0..take {
            output[off + i] = input[off + i] ^ ks[i];
        }
        off += take;
    }
    return Result.Ok(());
}

@[unsafe]
fun gcm_seal_impl(gcm: *Aes128Gcm, nonce: []u8, aad: []u8, plaintext: []u8,
                  out: []mut u8, force_sw: bool) -> Result![(), CryptoError] {
    if nonce.len() != 12 or out.len() != plaintext.len() + 16 {
        return Result.Err(CryptoError.InvalidLength);
    }
    var j0: [16]u8 = [0; 16];
    for i <- 0..12 {
        j0[i] = nonce[i];
    }
    j0[15] = 1;

    const ct_len = plaintext.len();
    gcm_ctr_crypt(gcm.aes.&, j0, plaintext, out[0..ct_len], force_sw)?;

    const use_pclmul = (not force_sw) and cpu_has("pclmul");
    const s = ghash(gcm.h, aad, out[0..ct_len], use_pclmul);
    const e0 = if force_sw {
        yield gcm.aes.encrypt_block_bitsliced(j0[..])?;
    } else {
        yield gcm.aes.encrypt_block(j0[..])?;
    };
    for i <- 0..16 {
        out[ct_len + (i as usize)] = s[i] ^ e0[i];
    }
    return Result.Ok(());
}

@[unsafe]
fun gcm_open_impl(gcm: *Aes128Gcm, nonce: []u8, aad: []u8, ciphertext_and_tag: []u8,
                  out: []mut u8, force_sw: bool) -> Result![(), CryptoError] {
    if nonce.len() != 12 or ciphertext_and_tag.len() < 16 {
        return Result.Err(CryptoError.InvalidLength);
    }
    const ct_len = ciphertext_and_tag.len() - 16;
    if out.len() != ct_len {
        return Result.Err(CryptoError.InvalidLength);
    }
    var j0: [16]u8 = [0; 16];
    for i <- 0..12 {
        j0[i] = nonce[i];
    }
    j0[15] = 1;

    const ct = ciphertext_and_tag[0..ct_len];
    const tag = ciphertext_and_tag[ct_len..ciphertext_and_tag.len()];

    const use_pclmul = (not force_sw) and cpu_has("pclmul");
    const s = ghash(gcm.h, aad, ct, use_pclmul);
    const e0 = if force_sw {
        yield gcm.aes.encrypt_block_bitsliced(j0[..])?;
    } else {
        yield gcm.aes.encrypt_block(j0[..])?;
    };
    var expected: [16]u8 = [0; 16];
    for i <- 0..16 {
        expected[i] = s[i] ^ e0[i];
    }
    if not ct_eq(expected[..], tag) {
        return Result.Err(CryptoError.AuthenticationFailed);
    }
    return gcm_ctr_crypt(gcm.aes.&, j0, ct, out, force_sw);
}

/// Encrypts `plaintext` and authenticates `aad`, writing `ciphertext || tag` into `out`.
pub fun Aes128Gcm.seal(self: *Self, nonce: []u8, aad: []u8,
                          plaintext: []u8, out: []mut u8) -> Result![(), CryptoError] {
    return gcm_seal_impl(self, nonce, aad, plaintext, out, false);
}

/// Verifies `ciphertext_and_tag` against `aad` in constant time and decrypts into `out`.
pub fun Aes128Gcm.open(self: *Self, nonce: []u8, aad: []u8,
                          ciphertext_and_tag: []u8, out: []mut u8) -> Result![(), CryptoError] {
    return gcm_open_impl(self, nonce, aad, ciphertext_and_tag, out, false);
}

/// Software-only bitsliced + constant-time GHASH seal (for cross-checking hardware fast paths).
pub fun Aes128Gcm.seal_sw(self: *Self, nonce: []u8, aad: []u8,
                             plaintext: []u8, out: []mut u8) -> Result![(), CryptoError] {
    return gcm_seal_impl(self, nonce, aad, plaintext, out, true);
}

/// Software-only bitsliced + constant-time GHASH open (for cross-checking hardware fast paths).
pub fun Aes128Gcm.open_sw(self: *Self, nonce: []u8, aad: []u8,
                             ciphertext_and_tag: []u8, out: []mut u8) -> Result![(), CryptoError] {
    return gcm_open_impl(self, nonce, aad, ciphertext_and_tag, out, true);
}

/// Allocates a `Vec![u8]` containing `ciphertext || tag`.
pub fun Aes128Gcm.seal_vec(self: *Self, nonce: []u8, aad: []u8,
                              plaintext: []u8) -> Result![collections.Vec![u8], CryptoError] {
    if nonce.len() != 12 {
        return Result.Err(CryptoError.InvalidLength);
    }
    var out = collections.Vec![u8](cap: plaintext.len() + 16);
    for _ <- 0..(plaintext.len() + 16) {
        out.push(0);
    }
    self.seal(nonce, aad, plaintext, out[..])?;
    return Result.Ok(out);
}

/// Verifies `ciphertext_and_tag` and returns the decrypted plaintext as a `Vec![u8]`.
pub fun Aes128Gcm.open_vec(self: *Self, nonce: []u8, aad: []u8,
                              ciphertext_and_tag: []u8) -> Result![collections.Vec![u8], CryptoError] {
    if nonce.len() != 12 or ciphertext_and_tag.len() < 16 {
        return Result.Err(CryptoError.InvalidLength);
    }
    const ct_len = ciphertext_and_tag.len() - 16;
    var out = collections.Vec![u8](cap: ct_len);
    for _ <- 0..ct_len {
        out.push(0);
    }
    self.open(nonce, aad, ciphertext_and_tag, out[..])?;
    return Result.Ok(out);
}
