//@ rule: generic.interface
// A generic method of an interface, met under other names for its type parameters.
interface Sink { fun put(self: *mut Self, n: i64); }
struct Out![S: Sink] { to: *mut S; }
interface Source {
    fun send![S: Sink](self: *Self, to: *mut S) -> bool;
    fun wrap![S: Sink](self: *Self, to: Out![S]);
}

struct Sum { n: i64; fun put(self: *mut Self, n: i64) { self.n += n; } }
struct One {
    fun send![T: Sink](self: *Self, to: *mut T) -> bool { to.put(1); return true; }
    fun wrap![T: Sink](self: *Self, to: Out![T]) {}
}
struct Any1 {
    fun send![T](self: *Self, to: *mut T) -> bool { return false; }
    fun wrap![T: Sink](self: *Self, to: Out![T]) {}
}

fun total![F: Source](from: *F) -> i64 {
    var sum = Sum.{ n: 0 };
    _ = from.send(sum.&mut);
    return sum.n;
}
fun f(a: *One, b: *Any1) -> i64 { return total(a) + total(b); }
