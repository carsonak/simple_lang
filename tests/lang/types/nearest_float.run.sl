//@ rule: expr.convert
// A number becomes the nearest float, rounded once: while the program runs, in
// constants, in literals, and when read from text.
const IN_CONSTANT: f64 = 41207559199506427889 as f64;
const NARROW_CONSTANT: f32 = 18446745173221179393 as f32;
const NARROW_LITERAL: f32 = 1.10197442770004272;

fun whole(text: str) -> bigint { return bigint.from_str(text).unwrap_or(0); }
fun ratio(text: str) -> bigrat { return bigrat.from_str(text).unwrap_or(0 as bigrat); }
fun show(x: f64) { println(f"{x:.16e}"); }

fun main() {
    show(whole("41207559199506427889") as f64);
    show(whole("-41207559199506427889") as f64);
    show(IN_CONSTANT);
    // By way of f64 the next ones would end one step beside.
    show((whole("18446745173221179393") as f32) as f64);
    show(NARROW_CONSTANT as f64);
    show((ratio("110197442770004272/100000000000000000") as f32) as f64);
    show(NARROW_LITERAL as f64);
    show(f32.from_str("1.10197442770004272").unwrap_or(0.0) as f64);
    show(ratio("105581998732493898789370600143546/51477548811") as f64);
    // Numbers beyond every float, whose ratio is an ordinary one
    const large = 10 as bigint ** 400;
    show(((large * 3) as bigrat / (large * 4 + 1) as bigrat) as f64);
    show(large as f64);
    show((1 as bigrat / large as bigrat) as f64);
    show((1 as bigrat / (2 as bigint ** 1074) as bigrat) as f64);
    show((1 as bigrat / (2 as bigint ** 1075) as bigrat) as f64);
    println(f"{f64.from_str("+1e999")} {f64.from_str("+1e-999")} {f32.from_str("+1e39")} {f32.from_str("-1e-50")}");
}
