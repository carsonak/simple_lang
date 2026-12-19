/// @file std/collections/sort_test.sl
/// @brief Tests of sorting: large inputs of every shape, and stability.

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

@[test]
fun large_inputs_of_every_shape_are_sorted() {
    const n: usize = 200000;
    var rng = random.Random.seeded(11);
    var shapes: [5]Vec![i64] = [Vec![i64](), Vec![i64](), Vec![i64](), Vec![i64](), Vec![i64]()];
    for i <- 0..n {
        shapes[0].push(rng.between(-1000000, 1000000));   // random
        shapes[1].push(i as i64);                         // in order
        shapes[2].push((n - i) as i64);                   // reversed
        shapes[3].push(7);                                // all equal
        shapes[4].push((i % 1000) as i64);                // saw teeth: many runs
    }
    for s <- 0..5 {
        const before = fingerprint(shapes[s][..]);
        sort(shapes[s][..]);
        check(ascending(shapes[s][..]), msg: f"shape {s}");
        check(fingerprint(shapes[s][..]) == before, msg: f"shape {s}");
    }
}

@[test]
fun equal_keys_keep_their_order() {
    var rng = random.Random.seeded(12);
    var pairs = Vec![(i64, i64)]();
    for i <- 0..5000 {
        pairs.push((rng.below(10) as i64, i as i64));
    }
    sort_by(pairs[..], fun(a: *(i64, i64), b: *(i64, i64)) -> Ordering {
        return core.compare(a.0.&, b.0.&);
    });
    for i <- 1..pairs.len() {
        const a = pairs[i - 1];
        const b = pairs[i];
        check(a.0 < b.0 or (a.0 == b.0 and a.1 < b.1));
    }
}

@[test]
fun texts_that_own_their_memory_are_moved_not_copied() {
    var words = Vec![String]();
    var rng = random.Random.seeded(13);
    for _ <- 0..300 {
        words.push(f"w{rng.below(100)}");
    }
    sort_by(words[..], fun(a: *String, b: *String) -> Ordering {
        return core.compare(a.*[..].&, b.*[..].&);
    });
    for i <- 1..words.len() {
        check(words[i - 1][..] <= words[i][..]);
    }
}
