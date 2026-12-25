//@ rule: format.float
// The text of a float is the shortest that reads back as the same number.
struct P { x: f64; y: f32; }
fun main() {
    println(f"{1234567.89} {123456789.125} {0.1 + 0.2} {0.1} {0.5} {-2.5}");
    println(f"{3.0} {-0.0} {100000.0} {1000000.0} {9007199254740992.0}");
    // Where the exponent begins, on both sides.
    println(f"{0.0001} {0.00012345} {0.00001} {0.000099} {9999999999999998.0} {10000000000000000.0}");
    println(f"{5e-324} {2.2250738585072014e-308} {1.7976931348623157e308}");
    // An `f32` needs fewer digits.
    const small: f32 = 0.1;
    const third = (1.0 / 3.0) as f32;
    const large: f32 = 16777216.0;
    println(f"{small} {third} {large} {small as f64} {3.4028235e38 as f32} {1e-45 as f32}");
    // As in a program, a whole number has a point.
    println(f"{3.0:r} {small:r} {1e20:r} {P.{ x: 3.0, y: 0.1 }} {[1.0, 2.5]} {(1.0, 2)}");
    println(f"[{1.5:8}] [{0.1 + 0.2:<20}] [{3.0:>6r}] [{-1.5:07}] [{2.0:+}]");
    println(f"{1234567.89:.6g} {1234567.89:g} {0.1 + 0.2:.3g} {100000.0:g} {small:.8g} {1234567.89:.2f} {0.5:e}");
    const none = 0.0;
    println(f"{1.0 / none} {-1.0 / none:r} {none / none} {none / none:r}");
    // Both directions agree, for numbers of every size.
    var x = 1.0e-300;
    var wrong = 0;
    for _ <- 0..2000 {
        const text = f"{x}";
        if f64.from_str(text as str).unwrap_or(0.0) != x { wrong += 1; }
        x *= 1.9876543;
    }
    println(wrong);
}
