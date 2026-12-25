//@ rule: flow.if
//@ rule: flow.for_clauses
//@ rule: flow.then
//@ rule: flow.finally
//@ rule: expr.precedence
//@ rule: number.methods
fun find(xs: []i64, want: i64) -> str {
    for x <- xs { if x == want { return "found"; } } then { print("then "); } finally { print("finally "); }
    return "missing";
}
fun wrap(a: i8) -> i8 { return a.wrapping_add(1); }
fun main() {
    const a = 3;
    if a < 2 { println("small"); } else if a < 4 { println("medium"); } else { println("large"); }
    for var i = 0; i < 6; i += 2 { print(f"{i} "); }
    println("");
    const xs = [1, 2];
    println(find(xs[..], 2));
    println(find(xs[..], 5));
    println(f"{2 + 3 * 2 ** 3 ** 2} {(-2) ** 2} {1 | 2 & 3 ^ 1} {1 << 2 + 1} {not true or true} {-1 as u8 - 1} {wrap(127)}");
}
