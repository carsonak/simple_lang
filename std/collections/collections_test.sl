/// @file std/collections/collections_test.sl
/// @brief Tests of the containers.

import std.core;

fun numbers(count: i64) -> Vec![i64] {
    var v = Vec![i64]();
    for i <- 0..count { v.push(i); }
    return move v;
}

fun at(v: *Vec![i64], i: usize) -> i64 {
    return match v.get(i) { Option.Some(x) => x.*, Option.None => -1 };
}

@[test]
fun vec_grows_and_shrinks() {
    var v = numbers(100);
    assert(v.len() == 100 and v.cap() >= 100);
    assert(at(v.&, 0) == 0 and at(v.&, 99) == 99 and at(v.&, 100) == -1);
    v[5] = 50;
    v.swap(5, 6);
    assert(at(v.&, 5) == 6 and at(v.&, 6) == 50);
    v.truncate(3);
    assert(v.len() == 3);
    v.truncate(10);
    assert(v.len() == 3);
    assert(v.pop().unwrap_or(-1) == 2);
    v.clear();
    assert(v.is_empty() and v.pop().is_none());
}

@[test]
fun vec_sorts_numbers_and_texts() {
    var v = Vec![i64]();
    // Steps of 7 modulo 101 visit every number once.
    for i <- 0..101 { v.push(i * 7 % 101); }
    sort(v[..]);
    for i, x <- v.as_slice() { assert(x == i as i64); }

    var names = Vec![str]();
    names.push("pear"); names.push("apple"); names.push("fig"); names.push("");
    sort_by(names[..], fun(a: *str, b: *str) -> Ordering { return core.compare(a, b); });
    const sorted = ["", "apple", "fig", "pear"];
    for i, name <- names.as_slice() { assert(name == sorted[i]); }
}

@[test]
fun deque_works_at_both_ends() {
    var d = Deque![i64](cap: 2);
    for i <- 0..20 { d.push_back(i); d.push_front(-i); }
    assert(d.len() == 40);
    assert(d.pop_front().unwrap_or(0) == -19);
    assert(d.pop_back().unwrap_or(0) == 19);
    var sum = 0;
    for { match d.pop_front() { Option.Some(x) => { sum += x; } Option.None => { break; } } }
    assert(sum == 0 and d.len() == 0);
}

@[test]
fun heap_gives_the_largest_first() {
    var h = BinaryHeap![i64]();
    for i <- 0..50 { h.push(i * 13 % 50); }
    for i <- 0..50 { assert(h.pop().unwrap_or(-1) == 49 - i); }
    assert(h.pop().is_none());
}

@[test]
fun map_keeps_the_last_value_of_a_key() {
    var m = HashMap![str, i64]();
    assert(m.insert("a", 1).is_none());
    assert(m.insert("a", 2).unwrap_or(0) == 1);
    assert(m.len() == 1 and m.contains("a") and not m.contains("b"));
    match m.get_mut("a") { Option.Some(x) => { x.* += 5; } Option.None => {} }
    assert(m.remove("a").unwrap_or(0) == 7);
    assert(m.remove("a").is_none() and m.len() == 0);
}

@[test]
fun map_finds_its_keys_after_growing_and_removing() {
    var m = HashMap![i64, i64]();
    for i <- 0..1000 { _ = m.insert(i, i * i); }
    for i <- 0..1000 { if i % 3 == 0 { _ = m.remove(i); } }
    assert(m.len() == 666);
    for i <- 0..1000 {
        const found = match m.get(i) { Option.Some(x) => x.*, Option.None => -1 };
        assert(found == if i % 3 == 0 { yield -1; } else { yield i * i; });
    }
}

@[test]
fun map_owns_its_keys_and_values() {
    var m = HashMap![String, Vec![String]]();
    for i <- 0..40 {
        var v = Vec![String]();
        v.push(f"value {i}");
        _ = m.insert(f"key {i % 10}", move v);
    }
    assert(m.len() == 10);
    m.clear();
    assert(m.len() == 0);
}

@[test]
fun set_holds_each_value_once() {
    var s = HashSet![i64]();
    assert(s.insert(3) and not s.insert(3));
    assert(s.contains(3) and s.len() == 1);
    assert(s.remove(3) and not s.remove(3));
}

@[test]
fun bytebuf_joins_texts() {
    var b = ByteBuf(cap: 1);
    b.push_str("grüß");
    b.push_byte(33);
    assert(b.as_str() == "grüß!" and b.len() == 7);
    b.clear();
    assert(b.is_empty() and b.as_str() == "");
}

@[test] @[traps("RT0012")]
fun bytebuf_with_half_a_character_is_no_text() {
    var b = ByteBuf();
    b.push_byte(0xC3);
    println(b.as_str());
}

@[test]
fun is_empty_follows_len() {
    var list = List();
    var deque = Deque![i64]();
    var heap = BinaryHeap![i64]();
    var map = HashMap![i64, i64]();
    var set = HashSet![i64]();
    assert(list.is_empty() and deque.is_empty() and heap.is_empty() and map.is_empty() and set.is_empty());
    list.push(1 as Any);
    deque.push_back(1);
    heap.push(1);
    _ = map.insert(1, 1);
    _ = set.insert(1);
    assert(not list.is_empty() and not deque.is_empty() and not heap.is_empty() and not map.is_empty() and not set.is_empty());
}

struct Dropped {
    log: *core.Cell![i64];
    fun drop(self: *mut Self) { self.log.set(self.log.get() + 1); }
}

fun table(n: i64) -> HashMap![i64, Vec![i64]] {
    var m = HashMap![i64, Vec![i64]]();
    for i <- 0..n {
        var v = Vec![i64]();
        for j <- 0..i { v.push(j); }
        _ = m.insert(i, move v);
    }
    return m;
}

fun report_len(out: Chan![i64]) {
    const v = numbers(1000);
    out <- if v.arena.is_region() { yield -1; } else { yield v.len() as i64; };
}

@[test]
fun containers_allocate_from_the_active_region() {
    const log = core.Cell(0);
    var outer = Vec![i64]();
    region {
        // A callee gets a region only when the call hands it one.
        const plain = table(2);
        assert(not plain.arena.is_region());
        const m = table@(region: active_region())(50);
        assert(m.arena.is_region());
        match m.get(40) {
            Option.Some(v) => { assert(v.arena.is_region() and v.len() == 40); }
            Option.None => { assert(false); }
        }
        // Elements are still destroyed, and a container from outside stays there.
        var d = Vec![Dropped]();
        for i <- 0..20 { d.push(Dropped.{ log: log.& }); outer.push(i); }
        assert(not outer.arena.is_region());
        var q = Deque![i64](cap: 2);
        for i <- 0..9 { q.push_front(i); }
        assert(q.pop_back().unwrap_or(-1) == 0);
        // A coroutine must not allocate from the region of its spawner.
        const ch = Chan![i64](cap: 1);
        cor report_len(ch);
        assert(<-ch == 1000);
    }
    assert(log.get() == 20 and outer.len() == 20);
}
