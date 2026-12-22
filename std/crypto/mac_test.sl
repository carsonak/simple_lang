/// @file std/crypto/mac_test.sl
/// @brief RFC 4231 HMAC and RFC 5869 HKDF test vectors.

fun hex_slice(s: []u8) -> String {
    var out = String();
    for b <- s {
        out.push_str(f"{b:02x}"[..]);
    }
    return out;
}

@[test]
fun hmac_sha256_rfc4231_vectors() {
    // Test Case 1
    const k1: [20]u8 = [0x0b; 20];
    const t1 = hmac_sha256(k1[..], "Hi There" as []u8);
    check(hex_slice(t1[..]) ==
          "b0344c61d8db38535ca8afceaf0bf12b881dc200c9833da726e9376c2e32cff7");
    check(verify_hmac_sha256(k1[..], "Hi There" as []u8, t1[..]));

    // Test Case 2
    const t2 = hmac_sha256("Jefe" as []u8, "what do ya want for nothing?" as []u8);
    check(hex_slice(t2[..]) ==
          "5bdcc146bf60754e6a042426089575c75a003f089d2739839dec58b964ec3843");

    // Test Case 6 (key > block size = 131 bytes of 0xaa)
    const k6: [131]u8 = [0xaa; 131];
    const d6 = "Test Using Larger Than Block-Size Key - Hash Key First" as []u8;
    const t6 = hmac_sha256(k6[..], d6);
    check(hex_slice(t6[..]) ==
          "60e431591ee0b67f0d8a26aacbf5b77f8e0bc6213728c5140546040f0ee37f54");
}

@[test]
fun hmac_sha384_and_sha512_rfc4231() {
    const k1: [20]u8 = [0x0b; 20];
    const t384 = hmac_sha384(k1[..], "Hi There" as []u8);
    check(hex_slice(t384[..]) ==
          "afd03944d84895626b0825f4ab46907f15f9dadbe4101ec682aa034c7cebc59cfaea9ea9076ede7f4af152e8b2fa9cb6");

    const t512 = hmac_sha512(k1[..], "Hi There" as []u8);
    check(hex_slice(t512[..]) ==
          "87aa7cdea5ef619d4ff0b4241a1d6cb02379f4e2ce4ec2787ad0b30545e17cdedaa833b7d6b8a702038b274eaea3f4e4be9d914eeb61f1702e696c203a126854");
}

@[test]
fun hkdf_sha256_rfc5869_vectors() {
    // Test Case 1
    const ikm1: [22]u8 = [0x0b; 22];
    const salt1: [13]u8 = [0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 0x09, 0x0a, 0x0b, 0x0c];
    const info1: [10]u8 = [0xf0, 0xf1, 0xf2, 0xf3, 0xf4, 0xf5, 0xf6, 0xf7, 0xf8, 0xf9];
    const prk1 = hkdf_sha256_extract(salt1[..], ikm1[..]);
    check(hex_slice(prk1[..]) ==
          "077709362c2e32df0ddc3f0dc47bba6390b6c73bb50f9c3122ec844ad7c2b3e5");

    var okm1: [42]u8 = [0; 42];
    check(hkdf_sha256(salt1[..], ikm1[..], info1[..], okm1[..]).is_ok());
    check(hex_slice(okm1[..]) ==
          "3cb25f25faacd57a90434f64d0362f2a2d2d0a90cf1a5a4c5db02d56ecc4c5bf34007208d5b887185865");

    // Test Case 3 (empty salt and info)
    const empty: [0]u8 = [];
    const prk3 = hkdf_sha256_extract(empty[..], ikm1[..]);
    check(hex_slice(prk3[..]) ==
          "19ef24a32c717b167f33a91d6f648bdf96596776afdb6377ac434c1c293ccb04");
    var okm3: [42]u8 = [0; 42];
    check(hkdf_sha256_expand(prk3[..], empty[..], okm3[..]).is_ok());
    check(hex_slice(okm3[..]) ==
          "8da4e775a563c18f715f802a063c5a31b8a11f5c5ee1879ec3454e5f3c738d2d9d201395faa4b61a96c8");
}
