//@ rule: type.size
//@ rule: simd.type
// A `Simd![u64, 8]` is 64 bytes large and aligned to as many on this system, more than `malloc`
// gives. So whatever gives out memory has to know what goes in. Several of each: one alone may be
// aligned by luck.
import std.collections;
import std.core;
import std.sync;

type Wide = Simd![u64, 8];

struct Pair { tag: u8; wide: Wide; }
enum Either { Number(u8), Vector(Wide) }
enum Large { Small(u8), Two(u8, i128) }

interface Total { fun total(self: *Self) -> u64; }
fits Total for Pair { fun total(self: *Self) -> u64 { return sum(self.wide.&); } }

@[noinline]
fun wide(n: i64) -> Wide { return Wide.splat(n as u64); }

@[noinline]
fun sum(w: *Wide) -> u64 { return w.reduce_add(); }

@[noinline]
fun next(n: *i128) -> i128 { return n.* + 1; }

fun next_of(either: Union![i128, bool]) -> i128 {
    return match either { n: i128 => next(n.&), _b: bool => 0 };
}

@[noinline]
fun pair(n: i64) -> Pair { return Pair.{ tag: 1, wide: wide(n) }; }

fun largest_first(a: *Wide, b: *Wide) -> Ordering { return sum(b) <=> sum(a); }

fun main() {
    println(f"{align_of![u8]()} {align_of![i128]()} {align_of![Wide]()} {align_of![Pair]()}");
    println(f"{size_of![Wide]()} {size_of![Pair]()} {align_of![Either]()} {size_of![Either]()}");

    var vec: collections.Vec![Wide];
    var pairs: collections.Vec![Pair];
    var both_ends: collections.Deque![Wide];
    var by_number: collections.HashMap![i64, Wide];
    var maybe: collections.Vec![Option![Wide]];
    var owned: collections.Vec![core.Owned![Wide]];
    var objects: collections.Vec![core.Owned![Total]];
    var shared: collections.Vec![sync.Arc![Wide]];
    var anys: collections.Vec![Any];
    for i <- 0..9 {
        vec.push(wide(i));
        pairs.push(pair(i));
        both_ends.push_front(wide(i));
        _ = by_number.insert(i, wide(i));
        maybe.push(Option.Some(wide(i)));
        owned.push(core.Owned(wide(i)));
        objects.push(core.Owned(pair(i)) as core.Owned![Total]);
        shared.push(sync.Arc(wide(i)));
        anys.push(wide(i));
    }
    var totals: [8]u64;
    for w <- vec { totals[0] += sum(w.&); }
    for p <- pairs { totals[1] += sum(p.wide.&); }
    for w <- both_ends { totals[2] += sum(w.&); }
    for i <- 0..9 { totals[3] += sum(by_number[i].&); }
    for m <- maybe {
        match m { Option.Some(w) => { totals[4] += sum(w.&); }, Option.None => {}, }
    }
    for o <- owned { totals[5] += sum(o.*.&); }
    for o <- objects { totals[6] += o.*.total(); }
    for a <- shared { totals[7] += sum(a.*.&); }
    println(f"{totals}");

    // Sorting takes memory of its own, and a region's values move out of it at its end.
    var many: collections.Vec![Wide];
    for i <- 0..100 { many.push(wide(i * 37 % 100)); }
    collections.sort_by(many[..], largest_first);
    const moved = region {
        var inside: collections.Vec![Wide];
        for i <- 0..9 { inside.push(wide(i)); }
        yield inside;
    };
    println(f"{sum(many[0].&)} {sum(many[99].&)} {sum(moved[8].&)}");

    const seen = wide(3);
    const add = fun[seen](n: u64) -> u64 { return sum(seen.&) + n; };
    println(f"{add(1)}");

    match Either.Vector(wide(2)) {
        Either.Vector(w) => println(f"{sum(w.&)}"),
        Either.Number(n) => println(f"{n}"),
    }

    // An `i128` needs more than the counter of an `Rc` or `Arc` and the tag of an enum or union.
    const counted = core.Rc(wide(1));
    const number = core.Rc(41 as i128);
    const number_shared = sync.Arc(42 as i128);
    println(f"{sum(counted.*.&)} {next(number.*.&)} {next(number_shared.*.&)}");
    println(f"{size_of![Large]()} {align_of![Large]()} {size_of![Option![i64]]()} {align_of![Option![i64]]()}");
    const larges = [Large.Two(1, 50), Large.Small(2), Large.Two(3, 60)];
    for l <- larges {
        match l {
            Large.Two(_, n) => println(f"{next(n.&)}"),
            Large.Small(n) => println(f"{n}"),
        }
    }
    println(f"{next_of(70 as i128)} {next_of(true)}");
}
