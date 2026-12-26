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
    for i, x <- v[..] { assert(x == i as i64); }

    var names = Vec![str]();
    names.push("pear"); names.push("apple"); names.push("fig"); names.push("");
    sort_by(names[..], fun(a: *str, b: *str) -> Ordering { return core.compare(a, b); });
    const sorted = ["", "apple", "fig", "pear"];
    for i, name <- names[..] { assert(name == sorted[i]); }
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
    b.extend("grüß" as []u8);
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
fun reserve_makes_room_for_more() {
    var list = Vec.from([1, 2, 3]);
    list.reserve(10);
    const room = list.cap();
    assert(room >= 13 and list.len() == 3);
    list.reserve(10);
    assert(list.cap() == room);
    for i <- 0..10 { list.push(i); }
    assert(list.cap() == room);
    var bytes = ByteBuf.from(b"abc");
    bytes.reserve(100);
    bytes.extend("de" as []u8);
    assert(bytes.as_str() == "abcde");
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

@[test]
fun vecs_in_a_region_grow_in_place_or_move_whole() {
    region {
        // Alone, a list grows where it is; two growing in turn move.
        var a = Vec![i64]();
        var b = Vec![i64]();
        for i <- 0..50_000 {
            a.push(i);
            if i % 3 == 0 { b.push(-i); }
        }
        assert(a.arena.is_region() and b.arena.is_region());
        var sum: i64 = 0;
        for x <- a[..] { sum += x; }
        assert(a.len() == 50_000 and sum == 1_249_975_000);
        assert(b.len() == 16_667 and b[16_666] == -49_998);
        var c = Vec![String]();
        for i <- 0..3000 { c.push(f"{i}"); }
        assert(c[2999][..] == "2999");
    }
}

@[test]
fun vecs_on_the_heap_keep_their_elements_when_they_grow() {
    var v = Vec![String]();
    for i <- 0..20_000 { v.push(f"n{i}"); }
    assert(v[0][..] == "n0" and v[19_999][..] == "n19999");
}

@[test]
fun split_off_moves_the_tail_into_a_list_of_its_size() {
    var v = Vec![String]();
    for i <- 0..10 { v.push(f"{i}"); }
    const tail = v.split_off(7);
    assert(v.len() == 7 and tail.len() == 3 and tail.cap() == 3);
    assert(tail[0][..] == "7" and tail[2][..] == "9" and v[6][..] == "6");
    const none = v.split_off(7);
    assert(none.is_empty() and v.len() == 7);
}

@[test]
@[traps("RT0010")]
fun split_off_past_the_end_stops() {
    var v = Vec![i64]();
    v.push(1);
    _ = v.split_off(2);
}

@[test]
fun keys_that_share_most_bits_are_spread_over_a_map() {
    // Of 128 groups, 1024 keys by chance leave none empty; 100 allows for bad luck.
    for shift <- 0..54 {
        var groups = HashSet![u64]();
        var tags = HashSet![u64]();
        for i <- 0..1024 as u64 {
            const hash = core.hash_of_key((i << shift as u64).&, 0x1234567);
            _ = groups.insert(hash & 127);
            _ = tags.insert(hash >> 57);
        }
        assert(groups.len() > 100 and tags.len() > 100);
    }
}

@[no_dup]
struct NonDupToken {
    id: i64;
}

@[test]
fun bytebuf_extend_concat_and_append_handle_split_utf8() {
    // U+20AC '€' = E2 82 AC; U+1F680 '🚀' = F0 9F 9A 80 split across parts.
    const euro_head: [2]u8 = [0xE2, 0x82];
    const euro_tail_and_rocket_head: [3]u8 = [0xAC, 0xF0, 0x9F];
    const rocket_tail: [2]u8 = [0x9A, 0x80];
    const accent = "e\u{0301}" as []u8;
    const zwj = "\u{1F469}\u{200D}\u{1F680}" as []u8;

    var buf = ByteBuf(cap: 0);
    buf.extend();
    assert(buf.is_empty());
    buf.extend(euro_head[..], euro_tail_and_rocket_head[..], rocket_tail[..], accent, zwj);
    assert(buf.as_str() == "€🚀e\u{0301}\u{1F469}\u{200D}\u{1F680}");

    const parts = [euro_head[..], euro_tail_and_rocket_head[..], rocket_tail[..]];
    const joined = ByteBuf.concat(...parts);
    assert(joined.as_str() == "€🚀");
    assert(ByteBuf.concat().is_empty());

    var stolen = ByteBuf(cap: 0);
    stolen.append(move joined);
    assert(stolen.as_str() == "€🚀");
    stolen.append(ByteBuf.concat("!" as []u8));
    assert(stolen.as_str() == "€🚀!");
    stolen.append(ByteBuf(cap: 0));
    assert(stolen.as_str() == "€🚀!");
}

@[test]
fun vec_extend_concat_and_append() {
    const a = [1, 2];
    const b = [3, 4, 5];
    var v = Vec![i64]();
    v.extend();
    assert(v.is_empty());
    v.extend(a[..], b[..]);
    assert(v.len() == 5 and v[0] == 1 and v[4] == 5);

    const slices = [a[..], b[..]];
    const c = Vec.concat(a[..], b[..]);
    const c2 = Vec.concat(...slices);
    assert(c.len() == 5 and c[0] == 1 and c[4] == 5);
    assert(c2.len() == 5 and c2[2] == 3);
    assert(Vec![i64].concat().is_empty());

    // Non-Dup Vec.append moves elements zero-copy.
    var tok_a = Vec![NonDupToken]();
    var tok_b = Vec![NonDupToken]();
    tok_b.push(NonDupToken.{ id: 10 });
    tok_b.push(NonDupToken.{ id: 20 });
    tok_a.append(move tok_b);
    var tok_c = Vec![NonDupToken]();
    tok_c.push(NonDupToken.{ id: 30 });
    tok_a.append(move tok_c);
    assert(tok_a.len() == 3 and tok_a[0].id == 10 and tok_a[1].id == 20 and tok_a[2].id == 30);

    // Region-allocated concat and cross-region extend + append survive region exit.
    var outer = Vec![String]();
    region r {
        const s1 = [String("é"), String("🚀")];
        const s2 = [String("€")];
        const in_r = Vec.concat@(region: r)(s1[..], s2[..]);
        assert(in_r.arena.is_region() and in_r.len() == 3);
        outer.extend(s1[..]);
        outer.append(move in_r);
    }
    assert(outer.len() == 5 and outer[0] == "é" and outer[1] == "🚀" and outer[2] == "é" and outer[4] == "€");
}

@[test]
fun deque_reserve_extend_concat_and_append() {
    var d = Deque![i64]();
    d.push_back(2);
    d.push_front(1);
    d.push_back(3);
    _ = d.pop_front(); // head != 0, ring wrapped
    d.reserve(20);
    const a = [4, 5];
    const b = [6, 7];
    d.extend(a[..], b[..]);
    assert(d.len() == 6 and d[0] == 2 and d[1] == 3 and d[2] == 4 and d[5] == 7);

    const c = Deque.concat(a[..], b[..]);
    assert(c.len() == 4 and c[0] == 4 and c[3] == 7);
    assert(Deque![i64].concat().is_empty());

    // Non-Dup Deque.append
    var dt1 = Deque![NonDupToken]();
    var dt2 = Deque![NonDupToken]();
    dt2.push_back(NonDupToken.{ id: 7 });
    dt2.push_front(NonDupToken.{ id: 6 });
    dt1.append(move dt2);
    var dt3 = Deque![NonDupToken]();
    dt3.push_back(NonDupToken.{ id: 8 });
    dt1.append(move dt3);
    assert(dt1.len() == 3 and dt1[0].id == 6 and dt1[1].id == 7 and dt1[2].id == 8);

    // Cross-region Deque.concat, extend, and append with String elements
    var outer = Deque![String]();
    region r {
        const s1 = [String("alpha"), String("β")];
        const in_r = Deque.concat@(region: r)(s1[..]);
        assert(in_r.arena.is_region() and in_r.len() == 2);
        outer.extend(s1[..]);
        outer.append(move in_r);
    }
    assert(outer.len() == 4 and outer[0] == "alpha" and outer[1] == "β" and outer[2] == "alpha" and outer[3] == "β");
}
