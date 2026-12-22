/// @file std/crypto/chacha20.sl
/// @brief ChaCha20 stream cipher (RFC 8439).

/// Performs one ChaCha quarter-round on `(a, b, c, d)` in place.
@[inline]
fun quarter_round(s: *mut [16]u32, ai: usize, bi: usize, ci: usize, di: usize) {
    var a = s[ai];
    var b = s[bi];
    var c = s[ci];
    var d = s[di];

    a = a.wrapping_add(b); d ^= a; d = d.rotl(16);
    c = c.wrapping_add(d); b ^= c; b = b.rotl(12);
    a = a.wrapping_add(b); d ^= a; d = d.rotl(8);
    c = c.wrapping_add(d); b ^= c; b = b.rotl(7);

    s[ai] = a;
    s[bi] = b;
    s[ci] = c;
    s[di] = d;
}

/// Computes a single 64-byte ChaCha20 block (RFC 8439 Section 2.3).
pub fun chacha20_block(key: []u8, counter: u32, nonce: []u8) -> Result![[64]u8, CryptoError] {
    if key.len() != 32 or nonce.len() != 12 {
        return Result.Err(CryptoError.InvalidLength);
    }

    var state: [16]u32 = [
        0x61707865, 0x3320646e, 0x79622d32, 0x6b206574,
        load_le_u32(key, 0),  load_le_u32(key, 4),  load_le_u32(key, 8),  load_le_u32(key, 12),
        load_le_u32(key, 16), load_le_u32(key, 20), load_le_u32(key, 24), load_le_u32(key, 28),
        counter,
        load_le_u32(nonce, 0), load_le_u32(nonce, 4), load_le_u32(nonce, 8),
    ];

    var w = state;
    for _ <- 0..10 {
        quarter_round(w.&mut, 0, 4, 8, 12);
        quarter_round(w.&mut, 1, 5, 9, 13);
        quarter_round(w.&mut, 2, 6, 10, 14);
        quarter_round(w.&mut, 3, 7, 11, 15);
        quarter_round(w.&mut, 0, 5, 10, 15);
        quarter_round(w.&mut, 1, 6, 11, 12);
        quarter_round(w.&mut, 2, 7, 8, 13);
        quarter_round(w.&mut, 3, 4, 9, 14);
    }

    var out: [64]u8 = [0; 64];
    for i <- 0..16 {
        store_le_u32(out[..], (i * 4) as usize, w[i].wrapping_add(state[i]));
    }
    return Result.Ok(out);
}

/// ChaCha20 stream cipher state (RFC 8439).
pub struct ChaCha20 {
    key: [32]u8;
    nonce: [12]u8;
    counter: u32;

    /// Creates a new ChaCha20 stream cipher with a 32-byte key, 12-byte nonce, and initial counter.
    pub fun new(key: []u8, nonce: []u8, counter: u32) -> Result![ChaCha20, CryptoError] {
        if key.len() != 32 or nonce.len() != 12 {
            return Result.Err(CryptoError.InvalidLength);
        }
        var k: [32]u8 = [0; 32];
        for i <- 0..32 {
            k[i] = key[i];
        }
        var n: [12]u8 = [0; 12];
        for i <- 0..12 {
            n[i] = nonce[i];
        }
        return Result.Ok(ChaCha20.{ key: k, nonce: n, counter: counter });
    }
}

/// XORs `input` with the ChaCha20 keystream and writes to `output`.
pub fun ChaCha20.xor_keystream(self: *mut Self, input: []u8, output: []mut u8) -> Result![(), CryptoError] {
    if input.len() != output.len() {
        return Result.Err(CryptoError.InvalidLength);
    }
    var offset: usize = 0;
    for offset < input.len() {
        const block = chacha20_block(self.key[..], self.counter, self.nonce[..])?;
        self.counter = self.counter.wrapping_add(1);
        const rem = input.len() - offset;
        const take = if rem < 64 { yield rem; } else { yield 64; };
        for i <- 0..take {
            output[offset + i] = input[offset + i] ^ block[i];
        }
        offset += take;
    }
    return Result.Ok(());
}
