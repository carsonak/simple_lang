/// @file std/random/random_test.sl
/// @brief Tests of the generator: the published ChaCha8 vectors, a sequence
///        that no later version may change, and fair bounds.

/// The first bytes of the stream as hex.
fun hex_of(r: *mut Random, n: usize) -> String {
    var bytes: [64]u8 = [0; 64];
    r.fill(bytes[..n]);
    var out = String();
    for b <- bytes[..n] {
        out.push_str(f"{b:02x}"[..]);
    }
    return out;
}

@[test]
fun chacha8_matches_the_published_vectors() {
    // ChaCha with 8 rounds, a key and a nonce of zero (draft-strombergson-
    // chacha-test-vectors, TC1), and a key of 0x01 followed by zeros (TC2).
    var zero = Random.with_key([0; 32]);
    check(hex_of(zero.&mut, 32) ==
          "3e00ef2f895f40d67f5bb8e81f09a5a12c840ec3ce9a7f3b181be188ef711a1e");
    var key: [32]u8 = [0; 32];
    key[0] = 1;
    var one = Random.with_key(key);
    check(hex_of(one.&mut, 16) == "cf5ee9a0494aa9613e05d5ed725b804b");
}

@[test]
fun a_seed_gives_the_same_numbers_in_every_version() {
    // Fixed once; a change here changes every program that uses a seed.
    var r = Random.seeded(42);
    check(r.u64() == 3536907876931541756);
    var again = Random.seeded(42);
    var other = Random.seeded(43);
    check(again.u64() == 3536907876931541756);
    check(other.u64() != 3536907876931541756);
}

@[test]
fun below_is_even_and_stays_below() {
    var r = Random.seeded(7);
    var counts: [6]i64 = [0; 6];
    for _ <- 0..60000 {
        const n = r.below(6);
        check(n < 6);
        counts[n as usize] += 1;
    }
    // Each count is 10000 give or take; 400 is about four standard deviations.
    for c <- counts {
        check(c > 9600 and c < 10400, msg: f"{c}");
    }
    check(r.below(1) == 0);
    check(r.between(-2, -2) == -2);
    const x = r.between(-9223372036854775807 - 1, 9223372036854775807);
    check(x == x);
}

@[test]
@[traps("RT0014")]
fun below_zero_stops_the_program() {
    var r = Random.seeded(1);
    _ = r.below(0);
}

@[test]
@[traps("RT0014")]
fun between_needs_an_order() {
    var r = Random.seeded(1);
    _ = r.between(3, 2);
}

@[test]
fun fractions_shuffles_and_picks() {
    var r = Random.seeded(3);
    for _ <- 0..1000 {
        const f = r.fraction();
        check(f >= 0.0 and f < 1.0);
    }
    check(not r.chance(0.0));
    check(r.chance(1.0));
    var v = [1, 2, 3, 4, 5, 6, 7, 8];
    r.shuffle(v[..]);
    var sum = 0;
    for x <- v {
        sum += x;
    }
    check(sum == 36);
    const empty: [0]i64 = [];
    check(r.pick(empty[..]).is_none());
    if const Some(p) = r.pick(v[..]) {
        check(p.* >= 1 and p.* <= 8);
    }
}

@[test]
fun numbers_come_one_by_one() {
    var r = Random.seeded(5);
    var count = 0;
    for n <- r.numbers(low: 1, high: 6, count: 100) {
        check(n >= 1 and n <= 6);
        count += 1;
    }
    check(count == 100);
    var seen = 0;
    for n <- r.numbers(low: 0, high: 1) {
        seen += 1;
        if seen == 50 {
            break;
        }
        check(n == 0 or n == 1);
    }
    check(seen == 50);
}

@[test]
fun a_generator_from_the_system_differs_each_time() {
    var a = Random();
    var b = Random();
    check(a.u64() != b.u64());
}
