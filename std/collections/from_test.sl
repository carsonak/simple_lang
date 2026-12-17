/// Collections made from a list of elements.

@[test]
fun vec_from() {
    const v = Vec.from(["a", "b"]);
    check(v[..] == ["a", "b"][..]);
    check(v.cap() == 2);
    check(Vec![i64].from([]).cap() == 0);
    const texts = Vec.from([String("one"), f"{2}"]);
    check(texts[1] == "2");
    check(Vec![u8].from([1, 2])[0] == 1);
}

@[test]
fun map_from() {
    const m = HashMap![String, String].from([(String("k1"), String("v1")), (String("k2"), String("v2"))]);
    check(m.len() == 2);
    check(m["k2"] == "v2");
    const last = HashMap.from([("k", String("first")), ("k", String("last"))]);
    check(last.len() == 1);
    check(last["k"] == "last");
}

/// `cap` means room for that many elements.
@[test]
fun map_room() {
    var none = HashMap![i64, i64]();
    check(none.cap() == 0);
    check(none.get(1).is_none());
    check(none.remove(1).is_none());
    check(not none.contains(1));
    none.clear();
    for key, value <- none { check(false, msg: f"{key} {value}"); }
    check(none == HashMap![i64, i64]());
    _ = none.insert(1, 2);
    check(none[1] == 2);
    for n <- 1 as usize..200 {
        var m = HashMap![usize, usize](cap: n);
        const room = m.cap();
        check(room >= n);
        for i <- 0 as usize..n { _ = m.insert(i, i); }
        check(m.cap() == room, msg: f"{n}");
    }
}

@[test]
fun set_deque_heap_from() {
    const s = HashSet.from([1, 2, 2]);
    check(s.len() == 2 and s.contains(2));
    var d = Deque.from([1, 2, 3]);
    d.push_back(4);
    check(d[0] == 1 and d[3] == 4);
    var h = BinaryHeap.from([2, 9, 4]);
    check(h.pop().unwrap_or(0) == 9);
    check(h.len() == 2);
}

/// Made in a region, and moved out of it.
@[test]
fun from_in_region() {
    const kept = region {
        const inside = HashMap.from([(f"a{1}", 1), (f"b{2}", 2)]);
        yield move inside;
    };
    check(kept["b2"] == 2);
    const empty = region { yield HashMap![i64, i64](); };
    check(empty.is_empty());
}
