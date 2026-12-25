//@ rule: const.type
// Each line prints a constant of the module, and the same computed by the program.
const HALF: f64 = 1 / 2;
const WIDTH: f64 = 10;
const QUARTER = WIDTH / 4;
const PARTS: [2]f64 = [1 / 2, 3 / 2];
const TENTH: f32 = 0.1;
const OVER = TENTH * 3 > 0.3;
const A: u8 = 200;
const D: i8 = 86;
const SHIFTED = (D << 7) >> 8;
const DROPPED = A << 1;
const FLIPPED = ~5;
const FLIPPED_IS_LESS = ~A < 60;
const SAME = WIDTH == 10;
const WHOLE = -2.7 as i64;
const CLOSEST = 1e10 as i32;
const NONE_BELOW = -3.5 as u8;
const LARGE = 1e30 as bigint;
const ORDERED = false < true and 'a' < 'b';
const LEAST: i8 = -128;
const MIXED = 1 / 2.5;
const EXACT: bigint = 2 ** 70 - 1;
fun main() {
    var one: f64 = 1; var three: f64 = 3; var width: f64 = 10; var tenth: f32 = 0.1;
    var a: u8 = 200; var d: i8 = 86; var five = 5; var real = -2.7; var large = 1e10; var below = -3.5;
    var huge = 1e30; var no = false; var least: i8 = -127; var two: bigint = 2;
    println(f"{HALF} {one / 2}");
    println(f"{QUARTER} {width / 4}");
    println(f"{PARTS} {[one / 2, three / 2]}");
    println(f"{OVER} {tenth * 3 > 0.3}");
    println(f"{SHIFTED} {(d << 7) >> 8}");
    println(f"{DROPPED} {a << 1}");
    println(f"{FLIPPED} {~five}");
    println(f"{FLIPPED_IS_LESS} {~a < 60}");
    println(f"{SAME} {width == 10}");
    println(f"{WHOLE} {real as i64}");
    println(f"{CLOSEST} {large as i32}");
    println(f"{NONE_BELOW} {below as u8}");
    println(f"{LARGE} {huge as bigint}");
    println(f"{ORDERED} {no < true and 'a' < 'b'}");
    println(f"{LEAST} {least - 1}");
    println(f"{MIXED} {one / 2.5}");
    println(f"{EXACT} {two ** 70 - 1}");
}
