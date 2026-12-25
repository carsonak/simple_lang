//@ rule: fun.c_variadic
// Also as a coroutine of its own.
extern "C" fun snprintf(buffer: RawPtr, size: usize, format: RawPtr, ...) -> i32;

@[unsafe]
fun main() {
    const small: u8 = 200;
    const length = wait cor snprintf(0 as RawPtr, 0, str_ptr("%d and %.1f\0"), small, 2.5);
    println(length);
}
