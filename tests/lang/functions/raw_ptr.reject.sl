//@ rule: unsafe.raw
//@ rule: unsafe.rawptr
extern "C" fun malloc(size: usize) -> RawPtr;
struct Box { raw: RawPtr; size: usize; }

fun from_pointer(p: *i64) { const r = p as RawPtr; }  //~ S0038
fun from_number() { const r = 0 as RawPtr; }          //~ S0038
fun parameter(r: RawPtr) -> bool { return r == r; }   //~ S0038 S0038
fun field(b: *Box) -> usize { return b.raw as usize; }  //~ S0038
fun literal(b: Box, size: usize) -> Box { return Box.{ raw: b.raw, size: size }; }  //~ S0038
fun called() { _ = malloc(8); }  //~ S0038
fun region_address() { const r = active_region(); }  //~ S0038

@[unsafe]
fun types(p: *i64, r: RawPtr) {
    _ = ptr_read![i64](p);         //~ S0010
    ptr_write![i64](p, 1);         //~ S0010
    _ = ptr_offset(p, 8);          //~ S0010
    _ = slice_from_raw![i64](p, 1);  //~ S0010
    drop_in_place![String](p);     //~ S0010
    const q: *i64 = r;             //~ S0010
    const s: RawPtr = p;           //~ S0010
    _ = r.*;                       //~ S0013
}
