/// @file std/crypto/sha2_test.sl
/// @brief NIST FIPS 180-4 test vectors for SHA-256, SHA-384, and SHA-512.

fun hex_of_32(d: [32]u8) -> String {
    var out = String();
    for b <- d {
        out.push_str(f"{b:02x}"[..]);
    }
    return out;
}

fun hex_of_48(d: [48]u8) -> String {
    var out = String();
    for b <- d {
        out.push_str(f"{b:02x}"[..]);
    }
    return out;
}

fun hex_of_64(d: [64]u8) -> String {
    var out = String();
    for b <- d {
        out.push_str(f"{b:02x}"[..]);
    }
    return out;
}

@[test]
fun sha256_nist_vectors() {
    check(hex_of_32(sha256("" as []u8)) ==
          "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
    check(hex_of_32(sha256("abc" as []u8)) ==
          "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
    check(hex_of_32(sha256("abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq" as []u8)) ==
          "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1");
}

@[test]
fun sha256_streaming_and_clone_transcript() {
    var h = Sha256();
    h.update("abcdbcdecdefdefgefgh" as []u8);
    // Snapshot mid-stream via digest() and dup()
    const mid = h.digest();
    var h_fork = h.dup();

    h.update("fghighijhijkijkljklm" as []u8);
    h.update("klmnlmnomnopnopq" as []u8);
    const full = h.finalize();
    check(hex_of_32(full) ==
          "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1");
    check(hex_of_32(mid) == hex_of_32(sha256("abcdbcdecdefdefgefgh" as []u8)));

    h_fork.update("fghighijhijkijkljklmklmnlmnomnopnopq" as []u8);
    check(hex_of_32(h_fork.finalize()) == hex_of_32(full));
}

@[test]
fun sha384_and_sha512_nist_vectors() {
    check(hex_of_48(sha384("" as []u8)) ==
          "38b060a751ac96384cd9327eb1b1e36a21fdb71114be07434c0cc7bf63f6e1da274edebfe76f65fbd51ad2f14898b95b");
    check(hex_of_48(sha384("abc" as []u8)) ==
          "cb00753f45a35e8bb5a03d699ac65007272c32ab0eded1631a8b605a43ff5bed8086072ba1e7cc2358baeca134c825a7");

    check(hex_of_64(sha512("" as []u8)) ==
          "cf83e1357eefb8bdf1542850d66d8007d620e4050b5715dc83f4a921d36ce9ce47d0d13c5d85f2b0ff8318d2877eec2f63b931bd47417a81a538327af927da3e");
    check(hex_of_64(sha512("abc" as []u8)) ==
          "ddaf35a193617abacc417349ae20413112e6fa4e89a97ea20a9eeee64b55d39a2192992a274fc1a836ba3c23a3feebbd454d4423643ce80e2a9ac94fa54ca49f");
    check(hex_of_64(sha512("abcdefghbcdefghicdefghijdefghijkefghijklfghijklmghijklmnhijklmnoijklmnopjklmnopqklmnopqrlmnopqrsmnopqrstnopqrstu" as []u8)) ==
          "8e959b75dae313da8cf4f72814fc143f8f7779c6eb9f7fa17299aeadb6889018501d289e4900f7e4331b99dec4b5433ac7d329eeb6dd26545e96e55b874be909");
}
