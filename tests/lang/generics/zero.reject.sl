//@ rule: generic.zero
// The caller hears of a type without a zero value, at the call.
import std.sync;

fun make![T]() -> T { return T(); }
fun through![T]() -> T { return make![T](); }
fun inside![T]() -> [2]T { return make![[2]T](); }
fun later![T]() -> T { const f = fun() -> T { return T(); }; return f(); }
fun given![T](value: T = T()) -> T { return move value; }
fun twice![T](n: i64, m: i64 = count![T](n)) -> i64 { return n + m; }
fun count![T](n: i64) -> i64 { _ = T(); return n; }
fun promised![T: Zero]() -> T { return T(); }

struct Slot![T] {
    value: T;
    fun reset(self: *mut Self) { self.value = T(); }
}
struct Started![T] {
    value: T;
    fun new() -> Self { return Started![T].{ value: T() }; }
}
fun Slot![E].empty() -> Self { return Slot![E].{ value: E() }; }

struct Sum![T] {
    value: T;
    op +(self: *Self, other: *Self) -> Self { return Sum![T].{ value: T() }; }
}
fun add![T](a: Sum![T], b: Sum![T]) -> Sum![T] { return a + b; }

fun f(n: *i64) {
    _ = make![*i64]();              //~ S0020
    _ = through![*i64]();           //~ S0020
    _ = inside![*i64]();            //~ S0020
    _ = later![*i64]();             //~ S0020
    _ = given![*i64]();             //~ S0020
    _ = twice![*i64](1);            //~ S0020
    _ = promised![*i64]();          //~ S0008
    const g = make![*i64];          //~ S0020
    var slot = Slot![*i64].{ value: n };
    slot.reset();                   //~ S0020
    _ = Slot![*i64].empty();        //~ S0020
    _ = Started![*i64]();           //~ S0020
    var s: Started![*i64];          //~ S0020
    _ = make![Started![*i64]]();    //~ S0020
    _ = sync.Atomic![*i64]();       //~ S0008
    _ = Sum![*i64].{ value: n } + Sum![*i64].{ value: n };     //~ S0028
    _ = add(Sum![*i64].{ value: n }, Sum![*i64].{ value: n }); //~ S0020
}

// What no caller could get right is a mistake of the function itself.
fun pointer![T]() -> *T { return T(); }                //~ S0010
fun of_pointer![T]() -> *T { return make![*T](); }     //~ S0020
fun variable![T]() { var _p: *T; }                     //~ S0020
fun uses_them() { _ = of_pointer![i64](); variable![i64](); }

// An interface has no body to see it in, so its methods say so.
interface Maker { fun reset![T](self: *Self, to: *mut T); }
struct Plain { n: i64; fun reset![T](self: *Self, to: *mut T) { to.* = T(); } }
fun made![M: Maker](by: *M) {}
fun g(p: *Plain) { _ = made(p); }                      //~ S0008
