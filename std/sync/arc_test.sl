/// @file std/sync/arc_test.sl
/// @brief Tests of `Arc`.

import std.core;

struct Count {
    cell: *core.Cell![i64];
    pub fun drop(self: *mut Self) { self.cell.set(self.cell.get() + 1); }
}

@[test]
fun the_last_owner_destroys_the_value() {
    const drops = core.Cell(0);
    {
        const a = Arc(Count.{ cell: drops.& });
        {
            const b = a.dup();
            assert(b.strong_count() == 2);
        }
        assert(a.strong_count() == 1);
        assert(drops.get() == 0);
    }
    assert(drops.get() == 1);
}

@[test]
fun compares_and_hashes_like_its_value() {
    const a = Arc(3);
    const b = Arc(3);
    const c = Arc(4);
    assert(a == b and a != c and a < c);
    var of_arc = core.Hasher();
    var of_value = core.Hasher();
    of_arc.add(a.&);
    of_value.add(3.&);
    assert(of_arc.finish() == of_value.finish());
}

@[test]
fun owners_in_several_coroutines_share_one_value() {
    const add = fun(total: Arc![Mutex![i64]], n: i64) { total.lock().* += n; };
    const total = Arc(Mutex(0));
    const a = cor add(total.dup(), 2);
    const b = cor add(total.dup(), 3);
    wait a;
    wait b;
    assert(total.lock().* == 5);
    assert(total.strong_count() == 1);
}

@[test] @[unsafe]
fun a_value_of_any_size_and_alignment_keeps_its_place() {
    const small = Arc(true);
    const wide = Arc(7 as i128);
    const nothing = Arc(());
    assert(small.* and wide.* == 7);
    assert((wide.*.& as RawPtr as usize) % align_of![i128]() == 0);
    assert(nothing.dup().strong_count() == 2);
}
