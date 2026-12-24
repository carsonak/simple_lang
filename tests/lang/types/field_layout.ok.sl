//@ rule: type.layout_c
@[layout(C)]
struct Point { x: i32; flag: u8; y: i32; }
extern "C" fun slang_rt_mem_set(dst: *mut Point, val: i32, n: i64);
@[unsafe]
fun clear(p: *mut Point) { slang_rt_mem_set(p, 0, 0); }
fun main() {
    var p = Point.{ x: 1, flag: 2, y: 3 };
    println(p.x + p.y);
    clear(p.&mut);
}
