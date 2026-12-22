/// @file std/crypto/ed25519_test.sl
/// @brief RFC 8032 test vectors and rejection tests for Ed25519.

fun ed_hex(s: []u8) -> String {
    var out = String();
    for b <- s {
        out.push_str(f"{b:02x}"[..]);
    }
    return out;
}

@[test]
fun ed25519_rfc8032_vectors() {
    // RFC 8032 Section 7.1, Test 1 (empty message)
    const sk1: [32]u8 = [
        0x9d, 0x61, 0xb1, 0x9d, 0xef, 0xfd, 0x5a, 0x60,
        0xba, 0x84, 0x4a, 0xf4, 0x92, 0xec, 0x2c, 0xc4,
        0x44, 0x49, 0xc5, 0x69, 0x7b, 0x32, 0x69, 0x19,
        0x70, 0x3b, 0xac, 0x03, 0x1c, 0xae, 0x7f, 0x60,
    ];
    const pk1 = ed25519_public_key(sk1);
    check(ed_hex(pk1[..]) == "d75a980182b10ab7d54bfed3c964073a0ee172f3daa62325af021a68f707511a");

    const empty: [0]u8 = [];
    const sig1 = ed25519_sign(sk1, empty[..]);
    check(ed_hex(sig1[..]) ==
          "e5564300c360ac729086e2cc806e828a84877f1eb8e5d974d873e065224901555fb8821590a33bacc61e39701cf9b46bd25bf5f0595bbe24655141438e7a100b");
    check(ed25519_verify(pk1, empty[..], sig1).is_ok());

    // RFC 8032 Section 7.1, Test 2 (1-byte message 0x72)
    const sk2: [32]u8 = [
        0x4c, 0xcd, 0x08, 0x9b, 0x28, 0xff, 0x96, 0xda,
        0x9d, 0xb6, 0xc3, 0x46, 0xec, 0x11, 0x4e, 0x0f,
        0x5b, 0x8a, 0x31, 0x9f, 0x35, 0xab, 0xa6, 0x24,
        0xda, 0x8c, 0xf6, 0xed, 0x4f, 0xb8, 0xa6, 0xfb,
    ];
    const pk2 = ed25519_public_key(sk2);
    check(ed_hex(pk2[..]) == "3d4017c3e843895a92b70aa74d1b7ebc9c982ccf2ec4968cc0cd55f12af4660c");
    const msg2: [1]u8 = [0x72];
    const sig2 = ed25519_sign(sk2, msg2[..]);
    check(ed_hex(sig2[..]) ==
          "92a009a9f0d4cab8720e820b5f642540a2b27b5416503f8fb3762223ebdb69da085ac1e43e15996e458f3613d0f11d8c387b2eaeb4302aeeb00d291612bb0c00");
    check(ed25519_verify(pk2, msg2[..], sig2).is_ok());

    // Tampered message -> rejected
    const bad_msg: [1]u8 = [0x73];
    check(ed25519_verify(pk2, bad_msg[..], sig2).is_err());

    // Tampered signature -> rejected
    var bad_sig = sig2;
    bad_sig[0] ^= 1;
    check(ed25519_verify(pk2, msg2[..], bad_sig).is_err());

    // Non-canonical S >= L -> rejected
    var non_canon = sig2;
    for i <- 32..64 {
        non_canon[i] = 0xff;
    }
    check(ed25519_verify(pk2, msg2[..], non_canon).is_err());
}
