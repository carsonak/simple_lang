/// @file std/crypto/poly1305.sl
/// @brief Poly1305 one-time authenticator (RFC 8439) using constant-time 26-bit limbs.

/// Streaming Poly1305 MAC state.
pub struct Poly1305 {
    r: [5]u64;
    pad: [4]u32;
    h: [5]u64;
    buf: [16]u8;
    buf_len: usize;

    /// Initializes Poly1305 with a 32-byte one-time key.
    pub fun new(key: []u8) -> Result![Poly1305, CryptoError] {
        if key.len() != 32 {
            return Result.Err(CryptoError.InvalidLength);
        }
        const t0 = load_le_u32(key, 0);
        const t1 = load_le_u32(key, 4);
        const t2 = load_le_u32(key, 8);
        const t3 = load_le_u32(key, 12);

        const r: [5]u64 = [
            (t0 & 0x03ffffff) as u64,
            (((t0 >> 26) | (t1 << 6)) & 0x03ffff03) as u64,
            (((t1 >> 20) | (t2 << 12)) & 0x03ffc0ff) as u64,
            (((t2 >> 14) | (t3 << 18)) & 0x03f03fff) as u64,
            ((t3 >> 8) & 0x000fffff) as u64,
        ];
        const pad: [4]u32 = [
            load_le_u32(key, 16),
            load_le_u32(key, 20),
            load_le_u32(key, 24),
            load_le_u32(key, 28),
        ];
        return Result.Ok(Poly1305.{
            r: r,
            pad: pad,
            h: [0, 0, 0, 0, 0],
            buf: [0; 16],
            buf_len: 0,
        });
    }
}

fun poly1305_block(st: *mut Poly1305, block: []u8, hibit: u64) {
    const r0 = st.r[0];
    const r1 = st.r[1];
    const r2 = st.r[2];
    const r3 = st.r[3];
    const r4 = st.r[4];

    const s1 = r1 * 5;
    const s2 = r2 * 5;
    const s3 = r3 * 5;
    const s4 = r4 * 5;

    var h0 = st.h[0] + (load_le_u32(block, 0) & 0x03ffffff) as u64;
    var h1 = st.h[1] + ((load_le_u32(block, 3) >> 2) & 0x03ffffff) as u64;
    var h2 = st.h[2] + ((load_le_u32(block, 6) >> 4) & 0x03ffffff) as u64;
    var h3 = st.h[3] + ((load_le_u32(block, 9) >> 6) & 0x03ffffff) as u64;
    var h4 = st.h[4] + ((load_le_u32(block, 12) >> 8) as u64 | hibit);

    const d0 = h0 * r0 + h1 * s4 + h2 * s3 + h3 * s2 + h4 * s1;
    var d1 = h0 * r1 + h1 * r0 + h2 * s4 + h3 * s3 + h4 * s2;
    var d2 = h0 * r2 + h1 * r1 + h2 * r0 + h3 * s4 + h4 * s3;
    var d3 = h0 * r3 + h1 * r2 + h2 * r1 + h3 * r0 + h4 * s4;
    var d4 = h0 * r4 + h1 * r3 + h2 * r2 + h3 * r1 + h4 * r0;

    var c = d0 >> 26;
    h0 = d0 & 0x03ffffff;
    d1 += c;
    c = d1 >> 26;
    h1 = d1 & 0x03ffffff;
    d2 += c;
    c = d2 >> 26;
    h2 = d2 & 0x03ffffff;
    d3 += c;
    c = d3 >> 26;
    h3 = d3 & 0x03ffffff;
    d4 += c;
    c = d4 >> 26;
    h4 = d4 & 0x03ffffff;
    h0 += c * 5;
    c = h0 >> 26;
    h0 &= 0x03ffffff;
    h1 += c;

    st.h[0] = h0;
    st.h[1] = h1;
    st.h[2] = h2;
    st.h[3] = h3;
    st.h[4] = h4;
}

/// Feeds `data` into the Poly1305 accumulator.
pub fun Poly1305.update(self: *mut Self, data: []u8) {
    if data.len() == 0 {
        return;
    }
    var offset: usize = 0;

    if self.buf_len > 0 {
        const need = 16 - self.buf_len;
        if data.len() < need {
            for i <- 0..data.len() {
                self.buf[self.buf_len + i] = data[i];
            }
            self.buf_len += data.len();
            return;
        }
        for i <- 0..need {
            self.buf[self.buf_len + i] = data[i];
        }
        const blk = self.buf;
        poly1305_block(self, blk[..], 1 << 24);
        self.buf_len = 0;
        offset = need;
    }

    for offset + 16 <= data.len() {
        poly1305_block(self, data[offset..offset + 16], 1 << 24);
        offset += 16;
    }

    const rem = data.len() - offset;
    for i <- 0..rem {
        self.buf[i] = data[offset + i];
    }
    self.buf_len = rem;
}

/// Finalizes Poly1305 and returns the 16-byte authentication tag.
@[unsafe]
pub fun Poly1305.finalize(self: *mut Self) -> [16]u8 {
    if self.buf_len > 0 {
        self.buf[self.buf_len] = 1;
        for i <- (self.buf_len + 1)..16 {
            self.buf[i] = 0;
        }
        const blk = self.buf;
        poly1305_block(self, blk[..], 0);
    }

    var h0 = self.h[0];
    var h1 = self.h[1];
    var h2 = self.h[2];
    var h3 = self.h[3];
    var h4 = self.h[4];

    var c = h1 >> 26; h1 &= 0x03ffffff;
    h2 += c; c = h2 >> 26; h2 &= 0x03ffffff;
    h3 += c; c = h3 >> 26; h3 &= 0x03ffffff;
    h4 += c; c = h4 >> 26; h4 &= 0x03ffffff;
    h0 += c * 5; c = h0 >> 26; h0 &= 0x03ffffff;
    h1 += c;

    var g0 = h0 + 5; c = g0 >> 26; g0 &= 0x03ffffff;
    var g1 = h1 + c; c = g1 >> 26; g1 &= 0x03ffffff;
    var g2 = h2 + c; c = g2 >> 26; g2 &= 0x03ffffff;
    var g3 = h3 + c; c = g3 >> 26; g3 &= 0x03ffffff;
    var g4 = h4.wrapping_add(c).wrapping_sub(1 << 26);

    const select_g = ct_barrier_u64((g4 >> 63) ^ 1);
    h0 = ct_select_u64(select_g, g0, h0);
    h1 = ct_select_u64(select_g, g1, h1);
    h2 = ct_select_u64(select_g, g2, h2);
    h3 = ct_select_u64(select_g, g3, h3);
    h4 = ct_select_u64(select_g, g4, h4);

    const w0 = (h0 | (h1 << 26)) as u32;
    const w1 = ((h1 >> 6) | (h2 << 20)) as u32;
    const w2 = ((h2 >> 12) | (h3 << 14)) as u32;
    const w3 = ((h3 >> 18) | (h4 << 8)) as u32;

    var f: u64 = (w0 as u64) + (self.pad[0] as u64);
    const out0 = f as u32;
    f = (w1 as u64) + (self.pad[1] as u64) + (f >> 32);
    const out1 = f as u32;
    f = (w2 as u64) + (self.pad[2] as u64) + (f >> 32);
    const out2 = f as u32;
    f = (w3 as u64) + (self.pad[3] as u64) + (f >> 32);
    const out3 = f as u32;

    var tag: [16]u8 = [0; 16];
    store_le_u32(tag[..], 0, out0);
    store_le_u32(tag[..], 4, out1);
    store_le_u32(tag[..], 8, out2);
    store_le_u32(tag[..], 12, out3);
    return tag;
}

/// Computes the 16-byte Poly1305 tag in one shot.
pub fun poly1305(key: []u8, data: []u8) -> Result![[16]u8, CryptoError] {
    var mac = Poly1305(key)?;
    mac.update(data);
    return Result.Ok(mac.finalize());
}
