/// @file std/crypto/mac.sl
/// @brief HMAC (RFC 2104 / RFC 4231) and HKDF (RFC 5869) over SHA-256, SHA-384, and SHA-512.

/// Streaming HMAC-SHA256.
pub struct HmacSha256 {
    inner: Sha256;
    opad_key: [64]u8;

    /// Initializes HMAC-SHA256 with `key`.
    pub fun new(key: []u8) -> HmacSha256 {
        var k_pad: [64]u8 = [0; 64];
        if key.len() > 64 {
            const hashed = sha256(key);
            for i <- 0..32 {
                k_pad[i] = hashed[i];
            }
        } else {
            for i <- 0..key.len() {
                k_pad[i] = key[i];
            }
        }

        var ipad: [64]u8 = [0; 64];
        var opad: [64]u8 = [0; 64];
        for i <- 0..64 {
            ipad[i] = k_pad[i] ^ 0x36;
            opad[i] = k_pad[i] ^ 0x5c;
        }

        var h = Sha256();
        h.update(ipad[..]);
        return HmacSha256.{ inner: h, opad_key: opad };
    }
}

/// Feeds `data` into the HMAC-SHA256 state.
pub fun HmacSha256.update(self: *mut Self, data: []u8) {
    self.inner.update(data);
}

/// Finalizes HMAC-SHA256 and returns the 32-byte tag.
pub fun HmacSha256.finalize(self: *mut Self) -> [32]u8 {
    const inner_digest = self.inner.finalize();
    var outer = Sha256();
    outer.update(self.opad_key[..]);
    outer.update(inner_digest[..]);
    return outer.finalize();
}

/// Computes HMAC-SHA256 in one shot.
pub fun hmac_sha256(key: []u8, data: []u8) -> [32]u8 {
    var mac = HmacSha256(key);
    mac.update(data);
    return mac.finalize();
}

/// Verifies an HMAC-SHA256 tag in constant time.
pub fun verify_hmac_sha256(key: []u8, data: []u8, tag: []u8) -> bool {
    const expected = hmac_sha256(key, data);
    return ct_eq(expected[..], tag);
}

/// Streaming HMAC-SHA384.
pub struct HmacSha384 {
    inner: Sha384;
    opad_key: [128]u8;

    /// Initializes HMAC-SHA384 with `key`.
    pub fun new(key: []u8) -> HmacSha384 {
        var k_pad: [128]u8 = [0; 128];
        if key.len() > 128 {
            const hashed = sha384(key);
            for i <- 0..48 {
                k_pad[i] = hashed[i];
            }
        } else {
            for i <- 0..key.len() {
                k_pad[i] = key[i];
            }
        }

        var ipad: [128]u8 = [0; 128];
        var opad: [128]u8 = [0; 128];
        for i <- 0..128 {
            ipad[i] = k_pad[i] ^ 0x36;
            opad[i] = k_pad[i] ^ 0x5c;
        }

        var h = Sha384();
        h.update(ipad[..]);
        return HmacSha384.{ inner: h, opad_key: opad };
    }
}

/// Feeds `data` into the HMAC-SHA384 state.
pub fun HmacSha384.update(self: *mut Self, data: []u8) {
    self.inner.update(data);
}

/// Finalizes HMAC-SHA384 and returns the 48-byte tag.
pub fun HmacSha384.finalize(self: *mut Self) -> [48]u8 {
    const inner_digest = self.inner.finalize();
    var outer = Sha384();
    outer.update(self.opad_key[..]);
    outer.update(inner_digest[..]);
    return outer.finalize();
}

/// Computes HMAC-SHA384 in one shot.
pub fun hmac_sha384(key: []u8, data: []u8) -> [48]u8 {
    var mac = HmacSha384(key);
    mac.update(data);
    return mac.finalize();
}

/// Streaming HMAC-SHA512.
pub struct HmacSha512 {
    inner: Sha512;
    opad_key: [128]u8;

    /// Initializes HMAC-SHA512 with `key`.
    pub fun new(key: []u8) -> HmacSha512 {
        var k_pad: [128]u8 = [0; 128];
        if key.len() > 128 {
            const hashed = sha512(key);
            for i <- 0..64 {
                k_pad[i] = hashed[i];
            }
        } else {
            for i <- 0..key.len() {
                k_pad[i] = key[i];
            }
        }

        var ipad: [128]u8 = [0; 128];
        var opad: [128]u8 = [0; 128];
        for i <- 0..128 {
            ipad[i] = k_pad[i] ^ 0x36;
            opad[i] = k_pad[i] ^ 0x5c;
        }

        var h = Sha512();
        h.update(ipad[..]);
        return HmacSha512.{ inner: h, opad_key: opad };
    }
}

/// Feeds `data` into the HMAC-SHA512 state.
pub fun HmacSha512.update(self: *mut Self, data: []u8) {
    self.inner.update(data);
}

/// Finalizes HMAC-SHA512 and returns the 64-byte tag.
pub fun HmacSha512.finalize(self: *mut Self) -> [64]u8 {
    const inner_digest = self.inner.finalize();
    var outer = Sha512();
    outer.update(self.opad_key[..]);
    outer.update(inner_digest[..]);
    return outer.finalize();
}

/// Computes HMAC-SHA512 in one shot.
pub fun hmac_sha512(key: []u8, data: []u8) -> [64]u8 {
    var mac = HmacSha512(key);
    mac.update(data);
    return mac.finalize();
}

/// HKDF-SHA256 Extract (RFC 5869): `PRK = HMAC-SHA256(salt, ikm)`.
/// If `salt` is empty, a 32-byte zero salt is used.
pub fun hkdf_sha256_extract(salt: []u8, ikm: []u8) -> [32]u8 {
    if salt.len() == 0 {
        const zeros: [32]u8 = [0; 32];
        return hmac_sha256(zeros[..], ikm);
    }
    return hmac_sha256(salt, ikm);
}

/// HKDF-SHA256 Expand (RFC 5869) into `okm`.
/// Returns `Err(CryptoError.OutputTooLong)` if `okm.len() > 255 * 32`.
pub fun hkdf_sha256_expand(prk: []u8, info: []u8, okm: []mut u8) -> Result![(), CryptoError] {
    if okm.len() > 255 * 32 {
        return Result.Err(CryptoError.OutputTooLong);
    }
    var prev: [32]u8 = [0; 32];
    var has_prev = false;
    var offset: usize = 0;
    var counter: u8 = 1;

    for offset < okm.len() {
        var mac = HmacSha256(prk);
        if has_prev {
            mac.update(prev[..]);
        }
        mac.update(info);
        const c_arr: [1]u8 = [counter];
        mac.update(c_arr[..]);
        prev = mac.finalize();
        has_prev = true;

        const rem = okm.len() - offset;
        const take = if rem < 32 { yield rem; } else { yield 32; };
        for i <- 0..take {
            okm[offset + i] = prev[i];
        }
        offset += take;
        counter = counter.wrapping_add(1);
    }
    return Result.Ok(());
}

/// One-shot HKDF-SHA256 (Extract + Expand) into `okm`.
pub fun hkdf_sha256(salt: []u8, ikm: []u8, info: []u8, okm: []mut u8) -> Result![(), CryptoError] {
    const prk = hkdf_sha256_extract(salt, ikm);
    return hkdf_sha256_expand(prk[..], info, okm);
}

/// HKDF-SHA384 Extract (RFC 5869): `PRK = HMAC-SHA384(salt, ikm)`.
/// If `salt` is empty, a 48-byte zero salt is used.
pub fun hkdf_sha384_extract(salt: []u8, ikm: []u8) -> [48]u8 {
    if salt.len() == 0 {
        const zeros: [48]u8 = [0; 48];
        return hmac_sha384(zeros[..], ikm);
    }
    return hmac_sha384(salt, ikm);
}

/// HKDF-SHA384 Expand (RFC 5869) into `okm`.
/// Returns `Result.Err(CryptoError.OutputTooLong)` if `okm.len() > 255 * 48`.
pub fun hkdf_sha384_expand(prk: []u8, info: []u8, okm: []mut u8) -> Result![(), CryptoError] {
    if okm.len() > 255 * 48 {
        return Result.Err(CryptoError.OutputTooLong);
    }
    var prev: [48]u8 = [0; 48];
    var has_prev = false;
    var offset: usize = 0;
    var counter: u8 = 1;

    for offset < okm.len() {
        var mac = HmacSha384(prk);
        if has_prev {
            mac.update(prev[..]);
        }
        mac.update(info);
        const c_arr: [1]u8 = [counter];
        mac.update(c_arr[..]);
        prev = mac.finalize();
        has_prev = true;

        const rem = okm.len() - offset;
        const take = if rem < 48 { yield rem; } else { yield 48; };
        for i <- 0..take {
            okm[offset + i] = prev[i];
        }
        offset += take;
        counter = counter.wrapping_add(1);
    }
    return Result.Ok(());
}

/// One-shot HKDF-SHA384 (Extract + Expand) into `okm`.
pub fun hkdf_sha384(salt: []u8, ikm: []u8, info: []u8, okm: []mut u8) -> Result![(), CryptoError] {
    const prk = hkdf_sha384_extract(salt, ikm);
    return hkdf_sha384_expand(prk[..], info, okm);
}
