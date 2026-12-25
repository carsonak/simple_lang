//@ rule: type.from_str
// Every number type reads itself from text, with the reason when it cannot.
fun main() {
    println(f"{i64.from_str("-42")} {i64.from_str("+7")} {u64.from_str("18446744073709551615")}");
    println(f"{i64.from_str("-9223372036854775808")} {i64.from_str("9223372036854775808")}");
    println(f"{i8.from_str("-128")} {i8.from_str("127")} {i8.from_str("128")} {i8.from_str("-129")}");
    println(f"{u8.from_str("-0")} {u8.from_str("-1")} {u12.from_str("4095")} {u12.from_str("4096")}");
    println(f"{u128.from_str("340282366920938463463374607431768211455")} {u128.from_str("340282366920938463463374607431768211456")}");
    println(f"{i128.from_str("-170141183460469231731687303715884105728")}");
    println(f"{i64.from_str("")} {i64.from_str("-")} {i64.from_str("1 2")} {i64.from_str(" 1")}");
    println(f"{f64.from_str("-1.5e3")} {f64.from_str("+0.25")} {f64.from_str("1e400")} {f64.from_str("1.5x")} {f64.from_str("")}");
    println(f"{f32.from_str("1e39")} {f32.from_str("2.5")}");
    println(f"{bigint.from_str("-123456789012345678901234567890")} {bigint.from_str("12a")}");
    println(f"{bigrat.from_str("6/-8")} {bigrat.from_str("-5")} {bigrat.from_str("1/0")} {bigrat.from_str("1/")}");
    println(f"{bigfloat.from_str("1.25e-3", 20)} {bigfloat.from_str("-2.5", 20)} {bigfloat.from_str("1e", 20)}");
    // Exact to the digits that were asked for, and a power of ten in no time.
    println(f"{parsed("123.456", 10):.6f} {parsed("0.1", 20):.18f} {bigfloat.from_i64(1234567, 7):.1f}");
    println(f"{(bigfloat.from_i64(1, 10) / bigfloat.from_i64(3, 10)):.10f}");
    println(f"{bigfloat.from_str("1e1000000", 5).is_ok()} {bigfloat.from_str("1e1000001", 5)} {bigfloat.from_str("0.1e-9223372036854775808", 5)}");
}

fun parsed(text: str, digits: i64) -> bigfloat {
    return bigfloat.from_str(text, digits).unwrap_or(bigfloat.from_i64(0, 1));
}
