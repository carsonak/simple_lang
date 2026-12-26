//@ rule: fun.list
import std.collections;

@[no_dup]
struct NoDup {
    x: i64;
}

fun main() {
    var s = String("abc");
    s.extend(b"raw");                            //~ S0010
    s.extend(s[..]);                             //~ S0042
    _ = String.concat(b"raw");                   //~ S0010

    var v = collections.Vec![NoDup]();
    const arr = [NoDup.{ x: 1 }];
    v.extend(arr[..]);                           //~ S0008
    _ = collections.Vec.concat(arr[..]);         //~ S0008
    _ = collections.Vec.concat();                //~ S0022

    var d = collections.Deque![NoDup]();
    d.extend(arr[..]);                           //~ S0008
    _ = collections.Deque.concat(arr[..]);       //~ S0008
}
