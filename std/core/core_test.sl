/// @file std/core/core_test.sl
/// @brief Tests of `Option`, `Result`, hashing, guards, cells, and shared values.

struct Count {
    cell: *Cell![i64];
    pub fun drop(self: *mut Self) { self.cell.set(self.cell.get() + 1); }
}

@[test]
fun option_hands_out_its_value() {
    const some: Option![i64] = Option.Some(4);
    const none: Option![i64] = Option.None;
    assert(some.is_some() and not some.is_none());
    assert(none.is_none() and not none.is_some());
    assert(some.unwrap_or(0) == 4);
    assert(none.unwrap_or(7) == 7);
    assert(some.map(fun(x: i64) -> i64 { return x * 2; }).unwrap_or(0) == 8);
    assert(none.map(fun(x: i64) -> i64 { return x * 2; }).is_none());
    const positive = fun(x: i64) -> Option![i64] {
        if x > 0 { return Option.Some(x); }
        return Option.None;
    };
    assert(some.and_then(positive).is_some());
    const negative: Option![i64] = Option.Some(-1);
    assert(negative.and_then(positive).is_none());
    assert(none.ok_or("missing").is_err());
}

@[test]
fun result_hands_out_one_of_two() {
    const ok: Result![i64, str] = Result.Ok(4);
    const err: Result![i64, str] = Result.Err("no");
    assert(ok.is_ok() and not ok.is_err());
    assert(err.is_err() and not err.is_ok());
    assert(ok.ok().unwrap_or(0) == 4);
    assert(err.ok().is_none());
    assert(err.unwrap_or(9) == 9);
    const longer = err.map_err(fun(s: str) -> i64 { return s.len() as i64; });
    match longer {
        Result.Ok(_) => panic("an Err became an Ok"),
        Result.Err(n) => assert(n == 2),
    }
}

fun half(n: i64) -> Result![i64, str] {
    if n % 2 != 0 { return Result.Err("odd"); }
    return Result.Ok(n / 2);
}
fun quarter(n: i64) -> Result![i64, str] { return Result.Ok(half(half(n)?)?); }

@[test]
fun question_mark_returns_the_first_error() {
    assert(quarter(12).unwrap_or(-1) == 3);
    assert(quarter(6).is_err());
    assert(quarter(3).is_err());
}

@[test]
fun compare_orders_values() {
    const name = fun(a: i64, b: i64) -> str {
        return match compare(a.&, b.&) {
            Ordering.Less => "less",
            Ordering.Equal => "equal",
            Ordering.Greater => "greater",
        };
    };
    assert(name(1, 2) == "less");
    assert(name(2, 2) == "equal");
    assert(name(3, -2) == "greater");
}

@[test]
fun fnv1a_gives_the_published_values() {
    assert(fnv1a_str("") == 0xcbf29ce484222325);
    assert(fnv1a_str("a") == 0xaf63dc4c8601ec8c);
    assert(fnv1a_str("foobar") == 0x85944171f73967e8);
    var parts = FnvHasher();
    parts.write_bytes("foo".as_bytes());
    parts.write_bytes("bar".as_bytes());
    assert(parts.finish() == fnv1a_str("foobar"));
}

@[test]
fun a_guard_runs_once_unless_dismissed() {
    const runs = Cell(0);
    const p = runs.&;
    {
        const g = guard(fun[p]() { p.set(p.get() + 1); });
        assert(runs.get() == 0);
    }
    assert(runs.get() == 1);
    {
        var g = guard(fun[p]() { p.set(p.get() + 1); });
        g.dismiss();
    }
    assert(runs.get() == 1);
}

@[test]
fun owned_and_shared_values_are_destroyed_once() {
    const drops = Cell(0);
    {
        const a = Rc(Count.{ cell: drops.& });
        {
            const b = a.clone();
            assert(b.strong_count() == 2);
        }
        assert(a.strong_count() == 1);
        assert(drops.get() == 0);
    }
    assert(drops.get() == 1);
    { const c = Arc(Count.{ cell: drops.& }); const d = c.clone(); }
    assert(drops.get() == 2);
    { const e = Owned(Count.{ cell: drops.& }); }
    assert(drops.get() == 3);
}

@[test]
fun a_refcell_can_be_lent_again_afterwards() {
    const c = RefCell(1);
    {
        const a = c.borrow();
        const b = c.borrow();
        assert(a.get().* + b.get().* == 2);
    }
    { var w = c.borrow_mut(); w.get_mut().* = 5; }
    assert(c.borrow().get().* == 5);
}

@[test] @[traps("RT0013")]
fun a_refcell_is_not_lent_twice_for_writing() {
    const c = RefCell(1);
    const a = c.borrow_mut();
    const b = c.borrow_mut();
}

@[test]
fun option_gives_up_its_value() {
    const dropped = Cell(0);
    var some = Option![Count].Some(Count.{ cell: dropped.& });
    {
        const taken = some.take();
        assert(taken.is_some() and some.is_none() and dropped.get() == 0);
    }
    assert(dropped.get() == 1);
    assert(some.take().is_none());
    var text = Option![String].Some(String("kept"));
    assert((text.take()).unwrap_or(String()).as_str() == "kept");
}

@[test]
fun a_string_grows_and_keeps_its_memory() {
    var s = String();
    assert(s.is_empty() and s.cap() == 0 and s.as_str() == "");
    for i <- 0..100 { s.push_str("ab"); s.push_char('é'); }
    assert(s.len() == 400 and s.as_str()[396..] == "abé");
    const cap = s.cap();
    s.clear();
    assert(s.is_empty() and s.cap() == cap);
    s.push_char('a'); s.push_char('é'); s.push_char('€'); s.push_char('😀');
    assert(s == "aé€😀" and s.as_bytes().len() == 10);
    var sized = String(cap: 100);
    sized.reserve(50);
    assert(sized.cap() == 100);
    sized.reserve(101);
    assert(sized.cap() >= 200 and sized.is_empty());
    assert(String("same") == String("same") and String("") == String());
}
