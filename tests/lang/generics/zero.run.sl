//@ rule: generic.zero
// Generic code that starts with a zero value, without a bound that says so.
import std.collections;
import std.sync;

struct Point { x: i64; y: i64; }

fun make![T]() -> T { return T(); }
fun declared![T]() -> T { var v: T; return move v; }
fun through![T]() -> T { return make![T](); }                    // the need goes on to the caller
fun inside![T]() -> [2]T { return make![[2]T](); }
fun later![T]() -> T { const f = fun() -> T { return T(); }; return f(); }
fun or_zero![T](value: Option![T] = Option![T].None) -> T {
    return match move value { Option.Some(v) => move v, Option.None => T() };
}
fun given![T](value: T = T()) -> T { return move value; }
fun twice![T](n: i64, m: i64 = count![T](n)) -> i64 { return n + m; }
fun count![T](n: i64) -> i64 { _ = T(); return n; }
fun odd![T](n: i64) -> T { if n == 0 { return T(); } return even![T](n - 1); }
fun even![T](n: i64) -> T { if n == 0 { return T(); } return odd![T](n - 1); }
fun promised![T: Zero]() -> T { return T(); }
fun number![T: Numeric](x: T) -> T { var sum = T(); sum += move x; return move sum; }

struct Slot![T] {
    value: T;
    fun of(value: T) -> Self { return Slot![T].{ value: move value }; }
    fun reset(self: *mut Self) { self.value = T(); }
}
struct Started![T] {
    value: T;
    fun new() -> Self { return Started![T].{ value: T() }; }
}
fun Slot![E].empty() -> Self { return Slot![E].{ value: E() }; }

interface Maker { fun reset![T: Zero](self: *Self, to: *mut T); }
struct Plain { n: i64; fun reset![T](self: *Self, to: *mut T) { to.* = T(); } }
fun made![M: Maker](by: *M) -> i64 {
    var n = 5;
    by.reset(n.&mut);
    return n + 1;
}

fun main() {
    println(f"{make![i64]()} {make![bool]()} {make![Point]()} {make![Option![*i64]]()}");
    println(f"{declared![f64]()} {through![String]().len()} {inside![u8]()} {later![i64]()}");
    println(f"{or_zero![i64]()} {or_zero(value: Option![i64].Some(4))} {given![i64]()} {given(value: 5)}");
    println(f"{odd![i64](4)} {promised![i64]()} {number(7)} {number(2.5)} {twice![i64](4)}");
    println(f"{make![collections.Vec![i64]]()} {through![Started![i64]]().value}");

    var slot = Slot.of(3);
    slot.reset();
    println(f"{slot.value} {Slot![i64].empty().value}");
    println(made(Plain.{ n: 0 }.&));

    // A type without a zero value works wherever none is needed.
    const n = 8;
    const kept = Slot.of(n.&);
    println(f"{kept.value.*} {given(value: n.&).*} {twice![*i64](1, m: 2)}");
    const lock = sync.Mutex(n.&);
    println(lock.lock().*.*);
}
