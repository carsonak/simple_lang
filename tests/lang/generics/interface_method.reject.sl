//@ rule: generic.interface
interface Sink { fun put(self: *mut Self, n: i64); }
interface Source { fun send![S: Sink](self: *Self, to: *mut S) -> bool; }

struct NoParam { fun send(self: *Self, to: *mut i64) -> bool { return true; } }
struct TwoParams { fun send![A, B](self: *Self, to: *mut A) -> bool { return true; } }
struct OtherParam { fun send![T: Sink](self: *Self, to: *T) -> bool { return true; } }
struct OtherResult { fun send![T: Sink](self: *Self, to: *mut T) -> i64 { return 1; } }
struct AsksMore { fun send![T: Sink + Copy](self: *Self, to: *mut T) -> bool { return true; } }

fun total![F: Source](from: *F) {}
fun f(a: *NoParam, b: *TwoParams, c: *OtherParam, d: *OtherResult, e: *AsksMore) {
    total(a);  //~ S0008
    total(b);  //~ S0008
    total(c);  //~ S0008
    total(d);  //~ S0008
    total(e);  //~ S0008
}
