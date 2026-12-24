//@ rule: fun.directive
//@ processor: x86_64
// C code expects integers below 32 bits widened: unsigned ones and `bool` by zeros, signed ones by
// their sign.
extern "C" fun takes(a: u8, b: i16, c: bool, d: u32, e: i64) -> i8;
extern "C" fun is_set(a: u16) -> bool;
@[unsafe]
fun call(x: u32) -> i8 {
    if is_set((x & 7) as u16) { return 0; }
    return takes((x & 255) as u8, (x & 7) as i16, x > 3, x, 1);
}
// CHECK-DAG: declare {{.*}}signext i8 @takes(i8 zeroext{{.*}}, i16 signext{{.*}}, i1 zeroext{{.*}}, i32{{[^sz]*}}, i64{{[^sz]*}})
// CHECK-DAG: declare {{.*}}zeroext i1 @is_set(i16 zeroext
@[unsafe]
fun main() { println(f"{call(300)}"); }
