//@ rule: format.value
// The text of a float may be long, and a NaN has no sign.
fun main() {
    const zero = 0.0;
    const nan = zero / zero;
    println(f"{nan} {-nan} {nan:+} {-nan:.1f} {1.0 / zero} {-1.0 / zero}");
    const long = f"{-1e300:.3f}";
    println(f"{long.len()} {long.as_str()[0..6]} {long.as_str()[302..]}");
}
