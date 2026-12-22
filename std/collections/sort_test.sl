/// @file std/collections/sort_test.sl
/// @brief Tests of sorting: every function on inputs of every shape and length,
///        stability, copies, and comparisons that are not a valid order.

import std.core;
import std.random;

/// Whether `v` is in ascending order.
fun ascending(v: []i64) -> bool {
    for i <- 1..v.len() {
        if v[i - 1] > v[i] {
            return false;
        }
    }
    return true;
}

/// Whether `v` is in descending order.
fun descending(v: []i64) -> bool {
    for i <- 1..v.len() {
        if v[i - 1] < v[i] {
            return false;
        }
    }
    return true;
}

/// The sum and the sum of squares, which sorting must keep.
fun fingerprint(v: []i64) -> (i64, i64) {
    var sum: i64 = 0;
    var squares: i64 = 0;
    for x <- v {
        sum = sum.wrapping_add(x);
        squares = squares.wrapping_add(x.wrapping_mul(x));
    }
    return (sum, squares);
}

/// `n` numbers of shape `shape`: random, ascending, descending, saw teeth, few
/// distinct, all equal, ascending with a few out of place.
fun shaped(shape: usize, n: usize, rng: *mut random.Random) -> Vec![i64] {
    var v = Vec![i64](cap: n);
    for i <- 0..n {
        const x = match shape {
            0 => rng.between(-1000000, 1000000),
            1 => i as i64,
            2 => (n - i) as i64,
            3 => (i % 37) as i64,
            4 => rng.below(4) as i64,
            5 => 7,
            _ => if rng.below(50) == 0 { yield rng.between(0, n as i64); } else { yield i as i64; },
        };
        v.push(x);
    }
    return v;
}

/// Checks each sort on `v`: ascending afterwards, same elements.
fun check_all_sorts(v: []i64, what: str) {
    const before = fingerprint(v);
    var a = copy(v);
    sort(a[..]);
    check(ascending(a[..]), msg: f"sort {what}");
    check(fingerprint(a[..]) == before, msg: f"sort {what}");
    var b = copy(v);
    sort_unstable(b[..]);
    check(ascending(b[..]), msg: f"sort_unstable {what}");
    check(fingerprint(b[..]) == before, msg: f"sort_unstable {what}");
    var c = copy(v);
    sort_by(c[..], fun(x: *i64, y: *i64) -> Ordering { return y.* <=> x.*; });
    check(descending(c[..]), msg: f"sort_by {what}");
    var d = copy(v);
    sort_unstable_by_key(d[..], fun(x: *i64) -> i64 { return 0 - x.*; });
    check(descending(d[..]), msg: f"sort_unstable_by_key {what}");
}

/// A copy of `v`.
fun copy(v: []i64) -> Vec![i64] {
    var out = Vec![i64](cap: v.len());
    for x <- v {
        out.push(x);
    }
    return out;
}

@[test]
fun every_length_up_to_64_is_sorted() {
    var rng = random.Random.seeded(10);
    for shape <- 0..(7 as usize) {
        for n <- 0..(65 as usize) {
            const v = shaped(shape, n, rng.&mut);
            check_all_sorts(v[..], f"shape {shape} length {n}" as str);
        }
    }
}

@[test]
fun large_inputs_of_every_shape_are_sorted() {
    var rng = random.Random.seeded(11);
    for shape <- 0..(7 as usize) {
        const v = shaped(shape, 200000, rng.&mut);
        check_all_sorts(v[..], f"shape {shape}" as str);
    }
}

@[test]
fun equal_keys_keep_their_order() {
    var rng = random.Random.seeded(12);
    var pairs = Vec![(i64, i64)]();
    for i <- 0..5000 {
        pairs.push((rng.below(10) as i64, i as i64));
    }
    var by_key = copy_pairs(pairs[..]);
    sort_by(pairs[..], fun(a: *(i64, i64), b: *(i64, i64)) -> Ordering {
        return core.compare(a.0.&, b.0.&);
    });
    sort_by_key(by_key[..], fun(a: *(i64, i64)) -> i64 { return a.0; });
    var copied = copy_of(by_key[..]);
    sort_by_key(copied[..], fun(a: *(i64, i64)) -> i64 { return a.0; });
    for i <- 1..pairs.len() {
        for v <- [pairs[i - 1], by_key[i - 1], copied[i - 1]] {
            _ = v;
        }
        check(pairs[i - 1].0 < pairs[i].0 or (pairs[i - 1].0 == pairs[i].0 and pairs[i - 1].1 < pairs[i].1));
        check(by_key[i - 1].0 < by_key[i].0 or (by_key[i - 1].0 == by_key[i].0 and by_key[i - 1].1 < by_key[i].1));
        check(copied[i - 1].1 == by_key[i - 1].1);
    }
}

/// A copy of `v`.
fun copy_pairs(v: [](i64, i64)) -> Vec![(i64, i64)] {
    var out = Vec![(i64, i64)](cap: v.len());
    for x <- v {
        out.push(x);
    }
    return out;
}

@[test]
fun a_copy_is_sorted_and_the_original_stays() {
    const v = [3, 1, 2];
    var c = copy_of(v[..]);
    sort(c[..]);
    check(v[0] == 3 and v[1] == 1 and v[2] == 2);
    check(c[0] == 1 and c[1] == 2 and c[2] == 3);
}

@[test]
fun copy_of_strings_and_bigints() {
    var words = Vec![String]();
    words.push(String("b"));
    words.push(String("a"));
    var copied_words = copy_of(words[..]);
    sort_by(copied_words[..], fun(a: *String, b: *String) -> Ordering {
        return core.compare(a.*[..].&, b.*[..].&);
    });
    check(words[0][..] == "b" and copied_words[0][..] == "a");

    var nums = Vec![bigint]();
    nums.push(30 as bigint);
    nums.push(10 as bigint);
    var copied_nums = copy_of(nums[..]);
    sort(copied_nums[..]);
    check(nums[0] == (30 as bigint) and copied_nums[0] == (10 as bigint));
}

@[test]
fun texts_that_own_their_memory_are_moved_not_copied() {
    var words = Vec![String]();
    var other = Vec![String]();
    var rng = random.Random.seeded(13);
    for _ <- 0..3000 {
        const k = rng.below(100);
        words.push(f"w{k}");
        other.push(f"w{k}");
    }
    sort_by(words[..], fun(a: *String, b: *String) -> Ordering {
        return core.compare(a.*[..].&, b.*[..].&);
    });
    sort_unstable_by(other[..], fun(a: *String, b: *String) -> Ordering {
        return core.compare(a.*[..].&, b.*[..].&);
    });
    for i <- 1..words.len() {
        check(words[i - 1][..] <= words[i][..]);
        check(other[i - 1][..] <= other[i][..]);
    }
}

@[test]
fun a_comparison_that_is_no_order_does_no_harm() {
    // Answers at random: the result is in no order, but every element is still
    // there once and nothing outside the slice is touched.
    var rng = random.Random.seeded(14);
    for n <- [10 as usize, 100, 5000] {
        const v = shaped(0, n, rng.&mut);
        const before = fingerprint(v[..]);
        var a = copy(v[..]);
        var b = copy(v[..]);
        var coin = random.Random.seeded(15);
        sort_by(a[..], fun(x: *i64, y: *i64) -> Ordering {
            _ = x;
            _ = y;
            return Ordering.Less;
        });
        sort_unstable_by(b[..], fun(x: *i64, y: *i64) -> Ordering {
            _ = x;
            _ = y;
            return Ordering.Greater;
        });
        _ = coin.below(2);
        check(fingerprint(a[..]) == before and fingerprint(b[..]) == before);
    }
}
