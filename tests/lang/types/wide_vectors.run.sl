//@ rule: type.size
//@ rule: simd.type
// Memory is aligned to 16 bytes, a `Simd![u64, 8]` is 64 bytes large. Each value lies in memory
// that something else gives out; several of each, as one alone may be aligned by luck.
import std.collections;
import std.core;

type Wide = Simd![u64, 8];

struct Pair { tag: u8; wide: Wide; }
enum Either { Number(u8), Vector(Wide) }
enum Large { Small(u8), Two(u8, i128) }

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

fun main() {
    println(f"{align_of![u8]()} {align_of![i128]()} {align_of![Wide]()} {align_of![Pair]()} {size_of![Wide]()}");

    var vec: collections.Vec![Wide];
    var pairs: collections.Vec![Pair];
    var shared: collections.Vec![core.Arc![Wide]];
    var anys: collections.Vec![Any];
    for i <- 0..9 {
        vec.push(wide(i));
        pairs.push(pair(i));
        shared.push(core.Arc(wide(i)));
        anys.push(wide(i));
    }
    var total: u64 = 0;
    for w <- vec { total += sum(w.&); }
    for p <- pairs { total += sum(p.wide.&); }
    for a <- shared { total += a.*.reduce_add(); }
    println(f"{total}");

    region {
        var inside: collections.Vec![Wide];
        for i <- 0..9 { inside.push(wide(i)); }
        println(f"{sum(inside[8].&)}");
    }

    const seen = wide(3);
    const add = fun[seen](n: u64) -> u64 { return seen.reduce_add() + n; };
    println(f"{add(1)}");

    match Either.Vector(wide(2)) {
        Either.Vector(w) => println(f"{sum(w.&)}"),
        Either.Number(n) => println(f"{n}"),
    }

    // An `i128` needs all 16 bytes of alignment too: behind the counter of an `Rc` or `Arc`, and
    // behind the tag of an enum or union.
    const counted = core.Rc(wide(1));
    const number = core.Rc(41 as i128);
    const number_shared = core.Arc(42 as i128);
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
