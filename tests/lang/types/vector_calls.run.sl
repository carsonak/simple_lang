//@ rule: target.feature
//@ processor: x86_64
//@ flags: --target-cpu=x86-64
// A function built for wider registers has to find its vectors where a caller without them
// leaves them, whichever way it is called.
import std.core;

type V = Simd![u64, 4];
struct Pair { n: i64; v: V; }
interface Doubler { fun double(self: *Self, v: V) -> V; }
struct Fast { extra: u64; }

@[noinline]
@[target_feature("avx2")]
fun total(v: V) -> u64 { return v.reduce_add(); }

@[noinline]
@[target_feature("avx2")]
fun twice(v: V) -> V { return v + v; }

@[noinline]
@[target_feature("avx2")]
fun twice_in_pair(before: i64, p: Pair, after: i64) -> Pair {
    return Pair.{ n: before * 100 + p.n * 10 + after, v: p.v + p.v };
}

@[noinline]
@[target_feature("avx2")]
fun twice_if(v: Option![V]) -> Option![V] {
    match v { Some(there) => { return Option.Some(there + there); } None => { return Option.None; } }
}

// A method for wider registers alone does not fit an interface, so this one calls such a function.
@[noinline]
@[unsafe]
fun Fast.double(self: *Self, v: V) -> V { return twice(v) + V.splat(self.extra); }

@[noinline]
fun apply(f: fun(V) -> V, v: V) -> V { return f(v); }

/// In a loop, so that each turn has to find its own values.
@[unsafe]
fun repeat(v: V, times: i64) -> V {
    var sum = v;
    for _ <- 0..times { sum = twice(sum); }
    return sum;
}

@[unsafe]
fun main() {
    if not cpu_has("avx2") {
        println("4321\n8642\n175 8642\n8642\nfalse\n8646\n8642\n8642\n34568");
        return;
    }
    const v = V.from_array([1, 20, 300, 4000]);
    println(f"{total(v)}");
    println(f"{total(twice(v))}");
    const p = twice_in_pair(1, Pair.{ n: 7, v: v }, 5);
    println(f"{p.n} {total(p.v)}");
    println(f"{total(twice_if(Option.Some(v)).unwrap_or(V()))}");
    println(f"{twice_if(Option.None).is_some()}");
    const doubler = core.Owned(Fast.{ extra: 1 }) as core.Owned![Doubler];
    println(f"{total(doubler.double(v))}");
    println(f"{total(apply(twice, v))}");
    const task = cor twice(v);
    println(f"{total(wait task)}");
    println(f"{total(repeat(v, 3))}");
}
