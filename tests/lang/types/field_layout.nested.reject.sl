//@ rule: type.layout_c
// The mark is needed by each struct that the other language sees, not only by the outer one.
struct Inner { x: u8; y: i64; z: u8; }
@[layout(C)] struct Outer { a: Inner; }
@[layout(C)] struct List { items: [2]Inner; next: *List; }
@[layout(C)] struct Node { next: *mut Node; inner: *Inner; }
extern "C" fun by_value(o: Outer); //~ S0065
extern "C" fun by_pointer(o: *Outer); //~ S0065
extern "C" fun in_array(l: *List); //~ S0065
extern "C" fun behind_field() -> *Node; //~ S0065
fun main() {}
