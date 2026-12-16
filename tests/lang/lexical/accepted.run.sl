//@ rule: lex.comment_line
//@ rule: lex.identifier
//@ rule: lex.float
//@ rule: lex.method_on_number
//@ rule: lex.arrow
/// A documentation comment.
fun let_(in: i64, exit: i64) -> i64 { return in + exit; } // `let`, `in`, `exit`: no keywords
fun main() {
    const while = 1; const fn = 2; const _a1 = 3;
    println(f"{let_(while, fn) + _a1}");
    println(f"{3.14} {1_000.5e-3} {1e10} {2_5E+3}");
    const a = 1;
    for i <- 0..2 { if a < -i { println("never"); } }
    const t = (7, 8);
    println(f"{t.1}");
}
