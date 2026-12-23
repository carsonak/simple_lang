//@ rule: fun.c_structs
// C library functions that take and give structs. C puts both parts of a complex number of floats
// into one register on some systems.
@[layout(c)]
struct Complex { re: f32; im: f32; }

@[layout(c)]
struct Division { quotient: i32; rest: i32; }

@[layout(c)]
struct LongDivision { quotient: i64; rest: i64; }

extern "C" fun cabsf(z: Complex) -> f32;
extern "C" fun conjf(z: Complex) -> Complex;
extern "C" fun div(a: i32, b: i32) -> Division;
extern "C" fun lldiv(a: i64, b: i64) -> LongDivision;

@[unsafe]
fun main() {
    const z = Complex.{ re: 3.0, im: 4.0 };
    const mirrored = conjf(z);
    println(f"{cabsf(z)} {mirrored.re} {mirrored.im}");
    const small = div(17, 5);
    const large = lldiv(-10000000001, 10);
    println(f"{small.quotient} {small.rest} {large.quotient} {large.rest}");
}
