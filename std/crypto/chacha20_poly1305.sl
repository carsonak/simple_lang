/// @file std/crypto/chacha20_poly1305.sl
/// @brief ChaCha20-Poly1305 AEAD (RFC 8439).

import std.collections;

/// ChaCha20-Poly1305 authenticated encryption with associated data.
pub struct ChaCha20Poly1305 {
    key: [32]u8;

    /// Creates a new ChaCha20-Poly1305 AEAD instance with a 32-byte key.
    pub fun new(key: []u8) -> Result![ChaCha20Poly1305, CryptoError] {
        if key.len() != 32 {
            return Result.Err(CryptoError.InvalidLength);
        }
        var k: [32]u8 = [0; 32];
        for i <- 0..32 {
            k[i] = key[i];
        }
        return Result.Ok(ChaCha20Poly1305.{ key: k });
    }
}

fun chacha_poly_tag(key: []u8, nonce: []u8, aad: []u8, ct: []u8) -> Result![[16]u8, CryptoError] {
    const block0 = chacha20_block(key, 0, nonce)?;
    var mac = Poly1305(block0[0..32])?;
    mac.update(aad);
    const aad_rem = aad.len() % 16;
    if aad_rem != 0 {
        const zeros: [16]u8 = [0; 16];
        mac.update(zeros[0..(16 - aad_rem)]);
    }
    mac.update(ct);
    const ct_rem = ct.len() % 16;
    if ct_rem != 0 {
        const zeros: [16]u8 = [0; 16];
        mac.update(zeros[0..(16 - ct_rem)]);
    }
    var lens: [16]u8 = [0; 16];
    store_le_u64(lens[..], 0, aad.len() as u64);
    store_le_u64(lens[..], 8, ct.len() as u64);
    mac.update(lens[..]);
    return Result.Ok(mac.finalize());
}

/// Encrypts `plaintext` and authenticates `aad`, writing `ciphertext || tag` to `out`.
/// `out.len()` must equal `plaintext.len() + 16`, and `nonce.len()` must equal 12.
pub fun ChaCha20Poly1305.seal(self: *Self, nonce: []u8, aad: []u8,
                               plaintext: []u8, out: []mut u8) -> Result![(), CryptoError] {
    if nonce.len() != 12 or out.len() != plaintext.len() + 16 {
        return Result.Err(CryptoError.InvalidLength);
    }
    var cipher = ChaCha20(self.key[..], nonce, 1)?;
    const ct_len = plaintext.len();
    cipher.xor_keystream(plaintext, out[0..ct_len])?;
    const tag = chacha_poly_tag(self.key[..], nonce, aad, out[0..ct_len])?;
    for i <- 0..16 {
        out[ct_len + (i as usize)] = tag[i];
    }
    return Result.Ok(());
}

/// Verifies `ciphertext_and_tag` against `aad` in constant time and decrypts into `out`.
/// `out.len()` must equal `ciphertext_and_tag.len() - 16`, and `nonce.len()` must equal 12.
pub fun ChaCha20Poly1305.open(self: *Self, nonce: []u8, aad: []u8,
                               ciphertext_and_tag: []u8, out: []mut u8) -> Result![(), CryptoError] {
    if nonce.len() != 12 or ciphertext_and_tag.len() < 16 {
        return Result.Err(CryptoError.InvalidLength);
    }
    const ct_len = ciphertext_and_tag.len() - 16;
    if out.len() != ct_len {
        return Result.Err(CryptoError.InvalidLength);
    }
    const ct = ciphertext_and_tag[0..ct_len];
    const tag = ciphertext_and_tag[ct_len..ciphertext_and_tag.len()];
    const expected = chacha_poly_tag(self.key[..], nonce, aad, ct)?;
    if not ct_eq(expected[..], tag) {
        return Result.Err(CryptoError.AuthenticationFailed);
    }
    var cipher = ChaCha20(self.key[..], nonce, 1)?;
    return cipher.xor_keystream(ct, out);
}

/// Allocates a `Vec![u8]` containing `ciphertext || tag`.
pub fun ChaCha20Poly1305.seal_vec(self: *Self, nonce: []u8, aad: []u8,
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
pub fun ChaCha20Poly1305.open_vec(self: *Self, nonce: []u8, aad: []u8,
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
