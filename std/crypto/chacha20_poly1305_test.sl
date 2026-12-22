/// @file std/crypto/chacha20_poly1305_test.sl
/// @brief RFC 8439 test vectors for ChaCha20, Poly1305, and ChaCha20-Poly1305 AEAD.

fun cc_must![T](r: Result![T, CryptoError]) -> T {
    return match move r {
        Result.Ok(v) => v,
        Result.Err(_) => panic("unexpected CryptoError"),
    };
}

fun hex_of_slice(s: []u8) -> String {
    var out = String();
    for b <- s {
        out.push_str(f"{b:02x}"[..]);
    }
    return out;
}

@[test]
fun chacha20_rfc8439_block_and_encrypt() {
    // RFC 8439 Section 2.3.2
    const key: [32]u8 = [
        0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07,
        0x08, 0x09, 0x0a, 0x0b, 0x0c, 0x0d, 0x0e, 0x0f,
        0x10, 0x11, 0x12, 0x13, 0x14, 0x15, 0x16, 0x17,
        0x18, 0x19, 0x1a, 0x1b, 0x1c, 0x1d, 0x1e, 0x1f,
    ];
    const nonce: [12]u8 = [0x00, 0x00, 0x00, 0x09, 0x00, 0x00, 0x00, 0x4a, 0x00, 0x00, 0x00, 0x00];
    const block = cc_must(chacha20_block(key[..], 1, nonce[..]));
    check(hex_of_slice(block[0..16]) == "10f1e7e4d13b5915500fdd1fa32071c4");
    check(hex_of_slice(block[48..64]) == "b5129cd1de164eb9cbd083e8a2503c4e");

    // RFC 8439 Section 2.4.2
    const nonce2: [12]u8 = [0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x4a, 0x00, 0x00, 0x00, 0x00];
    const pt = "Ladies and Gentlemen of the class of '99: If I could offer you only one tip for the future, sunscreen would be it." as []u8;
    var ct: [114]u8 = [0; 114];
    var c = cc_must(ChaCha20(key[..], nonce2[..], 1));
    check(c.xor_keystream(pt, ct[..]).is_ok());
    check(hex_of_slice(ct[0..16]) == "6e2e359a2568f98041ba0728dd0d6981");
    check(hex_of_slice(ct[96..114]) == "5af90bbf74a35be6b40b8eedf2785e42874d");
}

@[test]
fun poly1305_rfc8439_vector() {
    // RFC 8439 Section 2.5.2
    const key: [32]u8 = [
        0x85, 0xd6, 0xbe, 0x78, 0x57, 0x55, 0x6d, 0x33,
        0x7f, 0x44, 0x52, 0xfe, 0x42, 0xd5, 0x06, 0xa8,
        0x01, 0x03, 0x80, 0x8a, 0xfb, 0x0d, 0xb2, 0xfd,
        0x4a, 0xbf, 0xf6, 0xaf, 0x41, 0x49, 0xf5, 0x1b,
    ];
    const msg = "Cryptographic Forum Research Group" as []u8;
    const tag = cc_must(poly1305(key[..], msg));
    check(hex_of_slice(tag[..]) == "a8061dc1305136c6c22b8baf0c0127a9");
}

@[test]
fun chacha20_poly1305_rfc8439_aead() {
    // RFC 8439 Section 2.8.2
    const key: [32]u8 = [
        0x80, 0x81, 0x82, 0x83, 0x84, 0x85, 0x86, 0x87,
        0x88, 0x89, 0x8a, 0x8b, 0x8c, 0x8d, 0x8e, 0x8f,
        0x90, 0x91, 0x92, 0x93, 0x94, 0x95, 0x96, 0x97,
        0x98, 0x99, 0x9a, 0x9b, 0x9c, 0x9d, 0x9e, 0x9f,
    ];
    const nonce: [12]u8 = [0x07, 0x00, 0x00, 0x00, 0x40, 0x41, 0x42, 0x43, 0x44, 0x45, 0x46, 0x47];
    const aad: [12]u8 = [0x50, 0x51, 0x52, 0x53, 0xc0, 0xc1, 0xc2, 0xc3, 0xc4, 0xc5, 0xc6, 0xc7];
    const pt = "Ladies and Gentlemen of the class of '99: If I could offer you only one tip for the future, sunscreen would be it." as []u8;

    const aead = cc_must(ChaCha20Poly1305(key[..]));
    const sealed = cc_must(aead.seal_vec(nonce[..], aad[..], pt));
    check(sealed.len() == 114 + 16);
    check(hex_of_slice(sealed[0..16]) == "d31a8d34648e60db7b86afbc53ef7ec2");
    check(hex_of_slice(sealed[114..130]) == "1ae10b594f09e26a7e902ecbd0600691");

    const opened = cc_must(aead.open_vec(nonce[..], aad[..], sealed[..]));
    check(ct_eq(opened[..], pt));

    // Tamper tag -> AuthenticationFailed
    var bad: [130]u8 = [0; 130];
    for i <- 0..130 {
        bad[i] = sealed[i];
    }
    bad[129] ^= 1;
    check(aead.open_vec(nonce[..], aad[..], bad[..]).is_err());

    // Tamper AAD -> AuthenticationFailed
    var bad_aad = aad;
    bad_aad[0] ^= 1;
    check(aead.open_vec(nonce[..], bad_aad[..], sealed[..]).is_err());

    // Truncated ciphertext -> InvalidLength
    check(aead.open_vec(nonce[..], aad[..], sealed[0..15]).is_err());

    // Wrong key length -> InvalidLength
    const short_key: [16]u8 = [0; 16];
    check(ChaCha20Poly1305(short_key[..]).is_err());
}
