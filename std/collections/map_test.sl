/// @file std/collections/map_test.sl
/// @brief Tests of HashMap with many entries: growth, removal, and reuse of
///        removed slots.

@[test]
fun many_entries_are_all_found() {
    var map = HashMap![i64, i64]();
    for i <- 0..50_000 { _ = map.insert(i * 7919, i); }
    assert(map.len() == 50_000);
    for i <- 0..50_000 { assert(map.get_or(i * 7919, -1) == i); }
    assert(not map.contains(7918));
    assert(map.len() <= map.cap());
}

@[test]
fun removed_entries_are_gone_and_the_rest_stay() {
    var map = HashMap![i64, i64]();
    for i <- 0..20_000 { _ = map.insert(i, i * 2); }
    for i <- 0..20_000 {
        if i % 2 == 1 { assert(map.remove(i).unwrap_or(-1) == i * 2); }
    }
    assert(map.len() == 10_000);
    for i <- 0..20_000 { assert(map.contains(i) == (i % 2 == 0)); }
    var count = 0;
    for _, _ <- map { count += 1; }
    assert(count == 10_000);
}

@[test]
fun removing_and_adding_again_does_not_grow_without_end() {
    // Removed slots must be reused or cleared, or lookups would never end.
    var map = HashMap![i64, i64]();
    for round <- 0..200 {
        for i <- 0..100 { _ = map.insert(round * 1000 + i, i); }
        for i <- 0..100 { _ = map.remove(round * 1000 + i); }
    }
    assert(map.is_empty());
    assert(map.cap() < 1000);
    _ = map.insert(5, 6);
    assert(map.get_or(5, 0) == 6);
}

@[test]
fun string_keys_and_a_set() {
    var map = HashMap![String, i64]();
    var set = HashSet![String]();
    for i <- 0..2000 {
        _ = map.insert(f"key {i}", i);
        _ = set.insert(f"key {i % 100}");
    }
    assert(map.get_or("key 1234", -1) == 1234);
    assert(set.len() == 100);
    assert(set.contains("key 99"));
    assert(not set.contains("key 100"));
    map.clear();
    assert(map.is_empty());
    assert(not map.contains("key 1"));
}
