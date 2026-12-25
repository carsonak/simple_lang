//@ rule: type.layout_c
@[layout(C)] struct Inner { x: u8; y: i64; z: u8; }
@[layout(C)] struct Outer { a: Inner; }
@[layout(C)] struct Node { next: *mut Node; inner: *Inner; data: RawPtr; }
extern "C" fun by_value(o: Outer);
extern "C" fun behind_field() -> *Node;
fun main() {}
