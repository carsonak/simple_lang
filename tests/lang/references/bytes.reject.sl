//@ rule: ref.outlive
//@ rule: ref.signature
//@ rule: ref.change
// A pointer to a byte is a reference like any other.
fun local() -> *u8 { const b: u8 = 1; const p = b.&; return p; }  //~ S0041
fun id(p: *u8) -> *u8 { return p; }
fun passed() -> *u8 { const b: u8 = 1; return id(b.&); }  //~ S0041
fun stored() -> u8 {
    const first: u8 = 1;
    var p = first.&;
    { const b: u8 = 2; p = b.&; }
    return p.*;  //~ S0041
}
fun writer() -> *mut u8 { var b: u8 = 1; const p = b.&mut; return p; }  //~ S0041
fun moved(text: String) -> u8 {
    var bytes = move text;
    const first = bytes.as_bytes();
    bytes.push_str("x");
    return first[0];  //~ S0042
}
