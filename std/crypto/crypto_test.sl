/// @file std/crypto/crypto_test.sl
/// @brief Tests for endian helpers, constant-time operations, and CSPRNG.

@[test]
fun endian_load_store_roundtrip() {
    var buf: [16]u8 = [0; 16];
    store_le![u16](buf[..], 0, 0x1234);
    check(buf[0] == 0x34 and buf[1] == 0x12);
    check(load_le![u16](buf[..], 0) == 0x1234);

    store_be![u16](buf[..], 2, 0x1234);
    check(buf[2] == 0x12 and buf[3] == 0x34);
    check(load_be![u16](buf[..], 2) == 0x1234);

    store_le![u32](buf[..], 0, 0x12345678);
    check(buf[0] == 0x78 and buf[1] == 0x56 and buf[2] == 0x34 and buf[3] == 0x12);
    check(load_le![u32](buf[..], 0) == 0x12345678);

    store_be![u32](buf[..], 4, 0x12345678);
    check(buf[4] == 0x12 and buf[5] == 0x34 and buf[6] == 0x56 and buf[7] == 0x78);
    check(load_be![u32](buf[..], 4) == 0x12345678);

    store_le![u64](buf[..], 0, 0x0102030405060708);
    check(load_le![u64](buf[..], 0) == 0x0102030405060708);
    check(load_be![u64](buf[..], 0) == 0x0807060504030201);

    const v128: u128 = (0x0123456789abcdef as u128 << 64) | (0xfedcba9876543210 as u128);
    store_be![u128](buf[..], 0, v128);
    check(load_be![u128](buf[..], 0) == v128);
    store_le![u128](buf[..], 0, v128);
    check(load_le![u128](buf[..], 0) == v128);
}

@[test]
@[traps("RT0014")]
fun load_le_unsupported_width_traps() {
    const buf: [4]u8 = [1, 2, 3, 4];
    _ = load_le![u8](buf[..], 0);
}

@[test]
@[traps("RT0014")]
fun store_be_unsupported_width_traps() {
    var buf: [4]u8 = [0; 4];
    store_be![u8](buf[..], 0, 1);
}

@[test]
@[traps("RT0010")]
fun load_be_out_of_bounds_traps() {
    const buf: [3]u8 = [1, 2, 3];
    _ = load_be![u32](buf[..], 0);
}

@[test]
fun ct_helpers_and_bswap() {
    const a: [4]u8 = [1, 2, 3, 4];
    const b: [4]u8 = [1, 2, 3, 4];
    const c: [4]u8 = [1, 2, 3, 5];
    const d: [3]u8 = [1, 2, 3];
    check(ct_eq(a[..], b[..]));
    check(not ct_eq(a[..], c[..]));
    check(not ct_eq(a[..], d[..]));

    check(ct_select_u8(1, 0xaa, 0x55) == 0xaa);
    check(ct_select_u8(0, 0xaa, 0x55) == 0x55);
    check(ct_select_u64(1, 0x1122334455667788, 0) == 0x1122334455667788);
    check(ct_select_u64(0, 0x1122334455667788, 99) == 99);

    var z: [4]u8 = [1, 2, 3, 4];
    ct_zero(z[..]);
    check(z[0] == 0 and z[1] == 0 and z[2] == 0 and z[3] == 0);

    check(bswap16(0x1234) == 0x3412);
    check(bswap32(0x12345678) == 0x78563412);
    check(bswap64(0x0102030405060708) == 0x0807060504030201);
}

@[test]
fun csprng_produces_nonzero_distinct_blocks() {
    var a: [32]u8 = [0; 32];
    var b: [32]u8 = [0; 32];
    random_bytes(a[..]);
    check(try_random_bytes(b[..]).is_ok());
    check(not ct_eq(a[..], b[..]));

    var empty: [0]u8 = [];
    random_bytes(empty[..]);
    check(try_random_bytes(empty[..]).is_ok());
}
