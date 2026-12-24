//@ rule: fun.c_variadic
// The other arguments of a C function each go with their own type, widened by C's rules.
extern "C" fun snprintf(buffer: RawPtr, size: usize, format: RawPtr, ...) -> i32;

struct Text {
    bytes: [96]u8;

    @[unsafe]
    fun show(self: *Self, length: i32) {
        println(str_from_raw(self.bytes.& as RawPtr, length as i64));
    }
}

// The address of a text that ends with a zero.
@[unsafe]
fun c_text(text: str) -> RawPtr { return str_ptr(text); }

@[unsafe]
fun main() {
    var out = Text.{ bytes: [0; 96] };
    const at = out.bytes.&mut as RawPtr;
    const none = snprintf(at, 96, c_text("nothing else\0"));
    out.show(none);
    const small: i8 = -5;
    const large: u8 = 250;
    const half: f32 = 0.5;
    out.show(snprintf(at, 96, c_text("%d %u %d %.2f\0"), small, large, true, half));
    out.show(snprintf(at, 96, c_text("%s has %d parts\0"), c_text("this\0"), 3 as i32));
    // More than there are registers for them.
    out.show(snprintf(at, 96, c_text("%d %d %d %d %d %d %d %d\0"),
        1 as i32, 2 as i32, 3 as i32, 4 as i32, 5 as i32, 6 as i32, 7 as i32, 8 as i32));
    out.show(snprintf(at, 96, c_text("%.0f %.0f %.0f %.0f %.0f %.0f %.0f %.0f %.0f %.0f\0"),
        1.0, 2.0, 3.0, 4.0, 5.0, 6.0, 7.0, 8.0, 9.0, 10.0));
}
