//@ rule: iface.fits_block
//@ rule: generic.interface
interface Counter { fun next(self: *mut Self) -> i64; }
struct Steps { at: i64; fun next(self: *mut Self) -> i64 { self.at += 1; return self.at; } }
// Asks for less than the interface allows.
struct Always { value: i64; fun next(self: *Self) -> i64 { return self.value; } }
fun twice(c: *mut Counter) -> i64 { return c.next() + c.next(); }
fun twice_of![T: Counter](c: *mut T) -> i64 { return c.next() + c.next(); }
fun main() {
    var a = Steps.{ at: 0 };
    var b = Always.{ value: 5 };
    println(f"{twice(a.&mut as *mut Counter)} {twice(b.&mut as *mut Counter)} {twice_of(a.&mut)} {twice_of(b.&mut)}");
}
