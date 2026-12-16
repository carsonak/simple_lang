//@ rule: ref.outlive
//@ rule: ref.signature
//@ rule: ref.change
fun id(p: *u8) -> *u8 { return p; }
fun passed(b: *u8) -> *u8 { const p = id(b); return p; }
fun stored(first: *u8) -> u8 {
    var p = first;
    const b: u8 = 2;
    { p = b.&; }
    return p.*;
}
fun writer(b: *mut u8) -> *mut u8 { b.* = 1; return b; }
