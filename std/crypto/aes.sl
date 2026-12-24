/// @file std/crypto/aes.sl
/// @brief AES-128 block cipher (FIPS 197): constant-time bitsliced baseline and AES-NI fast path.

@[intrinsic("llvm.x86.aesni.aesenc")]
fun __aesni_aesenc(state: Simd![u64, 2], rkey: Simd![u64, 2]) -> Simd![u64, 2];

@[intrinsic("llvm.x86.aesni.aesenclast")]
fun __aesni_aesenclast(state: Simd![u64, 2], rkey: Simd![u64, 2]) -> Simd![u64, 2];

const RCON: [10]u8 = [0x01, 0x02, 0x04, 0x08, 0x10, 0x20, 0x40, 0x80, 0x1b, 0x36];

/// Packs 16 bytes into 8 bitsliced `u16` bitplanes (`planes[0]` = LSB .. `planes[7]` = MSB).
fun bytes_to_planes(b: []u8) -> [8]u16 {
    var p: [8]u16 = [0; 8];
    for i <- 0..16 {
        const byte = b[i] as u16;
        const shift = i as u16;
        p[0] |= (byte & 1) << shift;
        p[1] |= ((byte >> 1) & 1) << shift;
        p[2] |= ((byte >> 2) & 1) << shift;
        p[3] |= ((byte >> 3) & 1) << shift;
        p[4] |= ((byte >> 4) & 1) << shift;
        p[5] |= ((byte >> 5) & 1) << shift;
        p[6] |= ((byte >> 6) & 1) << shift;
        p[7] |= ((byte >> 7) & 1) << shift;
    }
    return p;
}

/// Unpacks 8 bitsliced `u16` bitplanes back into 16 bytes.
fun planes_to_bytes(p: [8]u16) -> [16]u8 {
    var out: [16]u8 = [0; 16];
    for i <- 0..16 {
        const shift = i as u16;
        const byte = ((p[0] >> shift) & 1)
            | (((p[1] >> shift) & 1) << 1)
            | (((p[2] >> shift) & 1) << 2)
            | (((p[3] >> shift) & 1) << 3)
            | (((p[4] >> shift) & 1) << 4)
            | (((p[5] >> shift) & 1) << 5)
            | (((p[6] >> shift) & 1) << 6)
            | (((p[7] >> shift) & 1) << 7);
        out[i] = byte as u8;
    }
    return out;
}

/// Constant-time bitsliced AES SubBytes (Boyar-Peralta 2012 depth-16 circuit, no tables).
fun bitslice_sub_bytes(p: *mut [8]u16) {
    const u0 = p[7];
    const u1 = p[6];
    const u2 = p[5];
    const u3 = p[4];
    const u4 = p[3];
    const u5 = p[2];
    const u6 = p[1];
    const u7 = p[0];

    const t1 = u0 ^ u3;
    const t2 = u0 ^ u5;
    const t3 = u0 ^ u6;
    const t4 = u3 ^ u5;
    const t5 = u4 ^ u6;
    const t6 = t1 ^ t5;
    const t7 = u1 ^ u2;
    const t8 = u7 ^ t6;
    const t9 = u7 ^ t7;
    const t10 = t6 ^ t7;
    const t11 = u1 ^ u5;
    const t12 = u2 ^ u5;
    const t13 = t3 ^ t4;
    const t14 = t6 ^ t11;
    const t15 = t5 ^ t11;
    const t16 = t5 ^ t12;
    const t17 = t9 ^ t16;
    const t18 = u3 ^ u7;
    const t19 = t7 ^ t18;
    const t20 = t1 ^ t19;
    const t21 = u6 ^ u7;
    const t22 = t7 ^ t21;
    const t23 = t2 ^ t22;
    const t24 = t2 ^ t10;
    const t25 = t20 ^ t17;
    const t26 = t3 ^ t16;
    const t27 = t1 ^ t12;

    const m1 = t13 & t6;
    const m2 = t23 & t8;
    const m3 = t14 ^ m1;
    const m4 = t19 & u7;
    const m5 = m4 ^ m1;
    const m6 = t3 & t16;
    const m7 = t22 & t9;
    const m8 = t26 ^ m6;
    const m9 = t20 & t17;
    const m10 = m9 ^ m6;
    const m11 = t1 & t15;
    const m12 = t4 & t27;
    const m13 = m12 ^ m11;
    const m14 = t2 & t10;
    const m15 = m14 ^ m11;
    const m16 = m3 ^ m2;
    const m17 = m5 ^ t24;
    const m18 = m8 ^ m7;
    const m19 = m10 ^ m15;
    const m20 = m16 ^ m13;
    const m21 = m17 ^ m15;
    const m22 = m18 ^ m13;
    const m23 = m19 ^ t25;
    const m24 = m22 ^ m23;
    const m25 = m22 & m20;
    const m26 = m21 ^ m25;
    const m27 = m20 ^ m21;
    const m28 = m23 ^ m25;
    const m29 = m28 & m27;
    const m30 = m26 & m24;
    const m31 = m20 & m23;
    const m32 = m27 & m31;
    const m33 = m27 ^ m25;
    const m34 = m21 & m22;
    const m35 = m24 & m34;
    const m36 = m24 ^ m25;
    const m37 = m21 ^ m29;
    const m38 = m32 ^ m33;
    const m39 = m23 ^ m30;
    const m40 = m35 ^ m36;
    const m41 = m38 ^ m40;
    const m42 = m37 ^ m39;
    const m43 = m37 ^ m38;
    const m44 = m39 ^ m40;
    const m45 = m42 ^ m41;
    const m46 = m44 & t6;
    const m47 = m40 & t8;
    const m48 = m39 & u7;
    const m49 = m43 & t16;
    const m50 = m38 & t9;
    const m51 = m37 & t17;
    const m52 = m42 & t15;
    const m53 = m45 & t27;
    const m54 = m41 & t10;
    const m55 = m44 & t13;
    const m56 = m40 & t23;
    const m57 = m39 & t19;
    const m58 = m43 & t3;
    const m59 = m38 & t22;
    const m60 = m37 & t20;
    const m61 = m42 & t1;
    const m62 = m45 & t4;
    const m63 = m41 & t2;

    const l0 = m61 ^ m62;
    const l1 = m50 ^ m56;
    const l2 = m46 ^ m48;
    const l3 = m47 ^ m55;
    const l4 = m54 ^ m58;
    const l5 = m49 ^ m61;
    const l6 = m62 ^ l5;
    const l7 = m46 ^ l3;
    const l8 = m51 ^ m59;
    const l9 = m52 ^ m53;
    const l10 = m53 ^ l4;
    const l11 = m60 ^ l2;
    const l12 = m48 ^ m51;
    const l13 = m50 ^ l0;
    const l14 = m52 ^ m61;
    const l15 = m55 ^ l1;
    const l16 = m56 ^ l0;
    const l17 = m57 ^ l1;
    const l18 = m58 ^ l8;
    const l19 = m63 ^ l4;
    const l20 = l0 ^ l1;
    const l21 = l1 ^ l7;
    const l22 = l3 ^ l12;
    const l23 = l18 ^ l2;
    const l24 = l15 ^ l9;
    const l25 = l6 ^ l10;
    const l26 = l7 ^ l9;
    const l27 = l8 ^ l10;
    const l28 = l11 ^ l14;
    const l29 = l11 ^ l17;

    p[7] = l6 ^ l24;
    p[6] = ~(l16 ^ l26);
    p[5] = ~(l19 ^ l28);
    p[4] = l6 ^ l21;
    p[3] = l20 ^ l22;
    p[2] = l25 ^ l29;
    p[1] = ~(l13 ^ l27);
    p[0] = ~(l6 ^ l23);
}

/// Evaluates the AES S-box on a single byte in constant time (used only during key schedule).
fun sbox_byte(x: u8) -> u8 {
    var block: [16]u8 = [0; 16];
    block[0] = x;
    var p = bytes_to_planes(block[..]);
    bitslice_sub_bytes(p.&mut);
    return planes_to_bytes(p)[0];
}

/// Constant-time bitsliced AES ShiftRows.
fun bitslice_shift_rows(p: *mut [8]u16) {
    for k <- 0..8 {
        const x = p[k];
        const r0 = x & 0x1111;
        const r1 = ((x & 0x2220) >> 4) | ((x & 0x0002) << 12);
        const r2 = ((x & 0x4400) >> 8) | ((x & 0x0044) << 8);
        const r3 = ((x & 0x8000) >> 12) | ((x & 0x0888) << 4);
        p[k] = r0 | r1 | r2 | r3;
    }
}

/// Rotates each 4-byte AES column in a bitplane by 1, 2, or 3 rows.
@[inline]
fun rot_col_1(x: u16) -> u16 {
    return ((x & 0xeeee) >> 1) | ((x & 0x1111) << 3);
}

@[inline]
fun rot_col_2(x: u16) -> u16 {
    return ((x & 0xcccc) >> 2) | ((x & 0x3333) << 2);
}

@[inline]
fun rot_col_3(x: u16) -> u16 {
    return ((x & 0x8888) >> 3) | ((x & 0x7777) << 1);
}

/// Constant-time bitsliced AES MixColumns.
fun bitslice_mix_columns(p: *mut [8]u16) {
    var a: [8]u16 = [0; 8];
    var b: [8]u16 = [0; 8];
    for k <- 0..8 {
        const x = p[k];
        const r1 = rot_col_1(x);
        const r2 = rot_col_2(x);
        const r3 = rot_col_3(x);
        a[k] = x ^ r1;
        b[k] = r1 ^ r2 ^ r3;
    }
    const a7 = a[7];
    p[0] = a7 ^ b[0];
    p[1] = a[0] ^ a7 ^ b[1];
    p[2] = a[1] ^ b[2];
    p[3] = a[2] ^ a7 ^ b[3];
    p[4] = a[3] ^ a7 ^ b[4];
    p[5] = a[4] ^ b[5];
    p[6] = a[5] ^ b[6];
    p[7] = a[6] ^ b[7];
}

fun bitslice_add_round_key(p: *mut [8]u16, rk: [8]u16) {
    for k <- 0..8 {
        p[k] ^= rk[k];
    }
}

/// AES-128 block cipher with constant-time bitsliced fallback and AES-NI fast path.
pub struct Aes128 {
    round_keys: [11][16]u8;
    bs_keys: [11][8]u16;

    /// Expands a 16-byte AES-128 key.
    pub fun new(key: []u8) -> Result![Aes128, CryptoError] {
        if key.len() != 16 {
            return Result.Err(CryptoError.InvalidLength);
        }
        var rks: [11][16]u8 = [[0; 16]; 11];
        for i <- 0..16 {
            rks[0][i] = key[i];
        }

        for r <- 1..11 {
            const prev = rks[r - 1];
            var t0 = sbox_byte(prev[13]) ^ RCON[r - 1];
            var t1 = sbox_byte(prev[14]);
            var t2 = sbox_byte(prev[15]);
            var t3 = sbox_byte(prev[12]);

            rks[r][0] = prev[0] ^ t0;
            rks[r][1] = prev[1] ^ t1;
            rks[r][2] = prev[2] ^ t2;
            rks[r][3] = prev[3] ^ t3;

            for c <- 1..4 {
                const off = c * 4;
                rks[r][off] = prev[off] ^ rks[r][off - 4];
                rks[r][off + 1] = prev[off + 1] ^ rks[r][off - 3];
                rks[r][off + 2] = prev[off + 2] ^ rks[r][off - 2];
                rks[r][off + 3] = prev[off + 3] ^ rks[r][off - 1];
            }
        }

        var bsk: [11][8]u16 = [[0; 8]; 11];
        for r <- 0..11 {
            bsk[r] = bytes_to_planes(rks[r][..]);
        }

        return Result.Ok(Aes128.{ round_keys: rks, bs_keys: bsk });
    }
}

@[inline]
fun load_simd_block(b: []u8) -> Simd![u64, 2] {
    return Simd![u64, 2].from_array([load_le_u64(b, 0), load_le_u64(b, 8)]);
}

@[inline]
fun store_simd_block(v: Simd![u64, 2]) -> [16]u8 {
    var out: [16]u8 = [0; 16];
    store_le_u64(out[..], 0, v.get(0));
    store_le_u64(out[..], 8, v.get(1));
    return out;
}

/// Hardware AES-NI single-block encryption.
@[unsafe]
@[target_feature("aes")]
fun aesni_encrypt_block(aes: *Aes128, block: []u8) -> [16]u8 {
    // ARM has a feature of this name too, with other instructions
    if target_has("sse2") {
        var s = load_simd_block(block) ^ load_simd_block(aes.round_keys[0][..]);
        for r <- 1..10 {
            s = __aesni_aesenc(s, load_simd_block(aes.round_keys[r][..]));
        }
        s = __aesni_aesenclast(s, load_simd_block(aes.round_keys[10][..]));
        return store_simd_block(s);
    }
    panic("AES-NI on another processor");
}

/// Constant-time bitsliced single-block encryption (no lookup tables).
pub fun Aes128.encrypt_block_bitsliced(self: *Self, block: []u8) -> Result![[16]u8, CryptoError] {
    if block.len() != 16 {
        return Result.Err(CryptoError.InvalidLength);
    }
    var p = bytes_to_planes(block);
    bitslice_add_round_key(p.&mut, self.bs_keys[0]);
    for r <- 1..10 {
        bitslice_sub_bytes(p.&mut);
        bitslice_shift_rows(p.&mut);
        bitslice_mix_columns(p.&mut);
        bitslice_add_round_key(p.&mut, self.bs_keys[r]);
    }
    bitslice_sub_bytes(p.&mut);
    bitslice_shift_rows(p.&mut);
    bitslice_add_round_key(p.&mut, self.bs_keys[10]);
    return Result.Ok(planes_to_bytes(p));
}

/// Encrypts a single 16-byte block, dispatching to AES-NI when available and
/// falling back to the constant-time bitsliced implementation.
@[unsafe]
pub fun Aes128.encrypt_block(self: *Self, block: []u8) -> Result![[16]u8, CryptoError] {
    if block.len() != 16 {
        return Result.Err(CryptoError.InvalidLength);
    }
    if target_has("sse2") and cpu_has("aes") {
        return Result.Ok(aesni_encrypt_block(self, block));
    }
    return self.encrypt_block_bitsliced(block);
}
