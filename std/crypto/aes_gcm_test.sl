/// @file std/crypto/aes_gcm_test.sl
/// @brief FIPS 197 AES-128 and NIST SP 800-38D AES-128-GCM test vectors.

fun aes_hex(s: []u8) -> String {
    var out = String();
    for b <- s {
        out.push_str(f"{b:02x}"[..]);
    }
    return out;
}

fun must![T](r: Result![T, CryptoError]) -> T {
    return match move r {
        Result.Ok(v) => v,
        Result.Err(_) => panic("unexpected CryptoError"),
    };
}

@[test]
fun aes128_fips197_appendix_b_and_c() {
    // FIPS 197 Appendix B
    const key_b: [16]u8 = [
        0x2b, 0x7e, 0x15, 0x16, 0x28, 0xae, 0xd2, 0xa6,
        0xab, 0xf7, 0x15, 0x88, 0x09, 0xcf, 0x4f, 0x3c,
    ];
    const pt_b: [16]u8 = [
        0x32, 0x43, 0xf6, 0xa8, 0x88, 0x5a, 0x30, 0x8d,
        0x31, 0x31, 0x98, 0xa2, 0xe0, 0x37, 0x07, 0x34,
    ];
    const aes_b = must(Aes128(key_b[..]));
    const ct_sw = must(aes_b.encrypt_block_bitsliced(pt_b[..]));
    const ct_hw = must(aes_b.encrypt_block(pt_b[..]));
    check(aes_hex(ct_sw[..]) == "3925841d02dc09fbdc118597196a0b32");
    check(aes_hex(ct_hw[..]) == "3925841d02dc09fbdc118597196a0b32");

    // FIPS 197 Appendix C.1
    const key_c: [16]u8 = [
        0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07,
        0x08, 0x09, 0x0a, 0x0b, 0x0c, 0x0d, 0x0e, 0x0f,
    ];
    const pt_c: [16]u8 = [
        0x00, 0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77,
        0x88, 0x99, 0xaa, 0xbb, 0xcc, 0xdd, 0xee, 0xff,
    ];
    const aes_c = must(Aes128(key_c[..]));
    check(aes_hex(must(aes_c.encrypt_block_bitsliced(pt_c[..]))[..]) == "69c4e0d86a7b0430d8cdb78070b4c55a");
    check(aes_hex(must(aes_c.encrypt_block(pt_c[..]))[..]) == "69c4e0d86a7b0430d8cdb78070b4c55a");
}

@[test]
fun aes128_gcm_nist_vectors_sw_and_hw() {
    // NIST GCM Test Case 1 (zero key, zero nonce, empty pt, empty aad)
    const k1: [16]u8 = [0; 16];
    const n1: [12]u8 = [0; 12];
    const empty: [0]u8 = [];
    const g1 = must(Aes128Gcm(k1[..]));
    var out1: [16]u8 = [0; 16];
    var out1_sw: [16]u8 = [0; 16];
    check(g1.seal(n1[..], empty[..], empty[..], out1[..]).is_ok());
    check(g1.seal_sw(n1[..], empty[..], empty[..], out1_sw[..]).is_ok());
    check(aes_hex(out1[..]) == "58e2fccefa7e3061367f1d57a4e7455a");
    check(aes_hex(out1_sw[..]) == "58e2fccefa7e3061367f1d57a4e7455a");

    // NIST GCM Test Case 2 (zero key, zero nonce, 16 zero bytes pt, empty aad)
    const pt2: [16]u8 = [0; 16];
    var out2: [32]u8 = [0; 32];
    var out2_sw: [32]u8 = [0; 32];
    check(g1.seal(n1[..], empty[..], pt2[..], out2[..]).is_ok());
    check(g1.seal_sw(n1[..], empty[..], pt2[..], out2_sw[..]).is_ok());
    check(aes_hex(out2[0..16]) == "0388dace60b6a392f328c2b971b2fe78");
    check(aes_hex(out2[16..32]) == "ab6e47d42cec13bdf53a67b21257bddf");
    check(ct_eq(out2[..], out2_sw[..]));

    // NIST GCM Test Case 4 (key = feffe992..., 60 bytes pt, 20 bytes aad)
    const k4: [16]u8 = [
        0xfe, 0xff, 0xe9, 0x92, 0x86, 0x65, 0x73, 0x1c,
        0x6d, 0x6a, 0x8f, 0x94, 0x67, 0x30, 0x83, 0x08,
    ];
    const n4: [12]u8 = [0xca, 0xfe, 0xba, 0xbe, 0xfa, 0xce, 0xdb, 0xad, 0xde, 0xca, 0xf8, 0x88];
    const aad4: [20]u8 = [
        0xfe, 0xed, 0xfa, 0xce, 0xde, 0xad, 0xbe, 0xef,
        0xfe, 0xed, 0xfa, 0xce, 0xde, 0xad, 0xbe, 0xef,
        0xab, 0xad, 0xda, 0xd2,
    ];
    const pt4: [60]u8 = [
        0xd9, 0x31, 0x32, 0x25, 0xf8, 0x84, 0x06, 0xe5,
        0xa5, 0x59, 0x09, 0xc5, 0xaf, 0xf5, 0x26, 0x9a,
        0x86, 0xa7, 0xa9, 0x53, 0x15, 0x34, 0xf7, 0xda,
        0x2e, 0x4c, 0x30, 0x3d, 0x8a, 0x31, 0x8a, 0x72,
        0x1c, 0x3c, 0x0c, 0x95, 0x95, 0x68, 0x09, 0x53,
        0x2f, 0xcf, 0x0e, 0x24, 0x49, 0xa6, 0xb5, 0x25,
        0xb1, 0x6a, 0xed, 0xf5, 0xaa, 0x0d, 0xe6, 0x57,
        0xba, 0x63, 0x7b, 0x39,
    ];
    const g4 = must(Aes128Gcm(k4[..]));
    var out4: [76]u8 = [0; 76];
    var out4_sw: [76]u8 = [0; 76];
    check(g4.seal(n4[..], aad4[..], pt4[..], out4[..]).is_ok());
    check(g4.seal_sw(n4[..], aad4[..], pt4[..], out4_sw[..]).is_ok());
    check(ct_eq(out4[..], out4_sw[..]));
    check(aes_hex(out4[0..16]) == "42831ec2217774244b7221b784d0d49c");
    check(aes_hex(out4[60..76]) == "5bc94fbc3221a5db94fae95ae7121a47");

    // Round-trip open (both hw and sw)
    const dec = must(g4.open_vec(n4[..], aad4[..], out4[..]));
    check(ct_eq(dec[..], pt4[..]));
    var dec_sw: [60]u8 = [0; 60];
    check(g4.open_sw(n4[..], aad4[..], out4[..], dec_sw[..]).is_ok());
    check(ct_eq(dec_sw[..], pt4[..]));

    // Tamper tag -> AuthenticationFailed
    var bad = out4;
    bad[75] ^= 1;
    check(g4.open_vec(n4[..], aad4[..], bad[..]).is_err());

    // Wrong key length -> InvalidLength
    const short_key: [8]u8 = [0; 8];
    check(Aes128Gcm(short_key[..]).is_err());
}
