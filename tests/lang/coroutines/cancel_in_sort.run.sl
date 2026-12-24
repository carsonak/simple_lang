//@ rule: coroutine.cancel
//@ timeout: 60
//@ matrix: level=0,2
// A task cancelled in the comparison of a sort, at each comparison in turn: every element is
// destroyed once, and a list that belongs to somebody else still holds every element once.
import std.collections;
import std.core;
import std.sync;

/// Tells one element from another, so that two mistakes do not make up for each other.
fun weight(key: i64) -> i64 { return key * key * key + 1; }

/// Adds its weight to `ended` when it is destroyed.
struct Item {
    key: i64;
    ended: *sync.Atomic![i64];
    fun drop(self: *mut Self) { _ = self.ended.fetch_add(weight(self.key)); }
}

fun total(keys: []i64) -> i64 {
    var sum = 0;
    for key <- keys { sum += weight(key); }
    return sum;
}

/// Compares numbers, and in comparison `at` says so on `news` and waits until it is cancelled.
fun stops(at: i64, news: Chan![bool]) -> fun(i64, i64) -> core.Ordering {
    const count = sync.Arc(sync.Atomic(initial: 0));
    const never = Chan![()](cap: 1);
    return fun[move count, news, never, at](a: i64, b: i64) -> core.Ordering {
        if count.fetch_add(1) + 1 == at {
            news <- true;
            <-never;
        }
        return core.compare(a.&, b.&);
    };
}

fun sort_own(keys: []i64, ended: *sync.Atomic![i64], at: i64, news: Chan![bool]) {
    var items = collections.Vec![Item]();
    for key <- keys { items.push(Item.{ key: key, ended: ended }); }
    const compare = stops(at, news);
    collections.sort_by(items[..], fun[compare](a: *Item, b: *Item) -> core.Ordering {
        return compare(a.key, b.key);
    });
    for i <- 1..items.len() { assert(items[i - 1].key <= items[i].key); }
    news <- false;
}

fun sort_lent(keys: []mut i64, at: i64, news: Chan![bool]) {
    const compare = stops(at, news);
    collections.sort_by(keys, fun[compare](a: *i64, b: *i64) -> core.Ordering {
        return compare(a.*, b.*);
    });
    news <- false;
}

/// Cuts the sort short in every one of its comparisons. How many there were.
fun cut_everywhere(keys: []i64) -> i64 {
    for at <- 1..100_000 {
        const ended = sync.Atomic(initial: 0);
        const news = Chan![bool](cap: 1);
        const own = cor sort_own(keys, ended.&, at, news);
        const is_cut = <-news;
        own.cancel();
        assert(ended.load() == total(keys));

        var list = collections.copy_of(keys);
        const lent = cor sort_lent(list[..], at, news);
        assert(<-news == is_cut);
        lent.cancel();
        assert(total(list[..]) == total(keys));
        if not is_cut { return at - 1; }
    }
    return -1;
}

fun main() {
    // Short: by insertion only.
    println(cut_everywhere([5, 3, 4, 1, 2, 2, 0][..]) > 6);
    // Two runs, of which the left one is the shorter, then the longer.
    for lengths <- [(33, 40), (40, 33)] {
        var keys = collections.Vec![i64]();
        for i <- 0..lengths.0 { keys.push(i * 2); }
        for i <- 0..lengths.1 { keys.push(i * 2 + 1); }
        println(cut_everywhere(keys[..]) > 73);
    }
}
