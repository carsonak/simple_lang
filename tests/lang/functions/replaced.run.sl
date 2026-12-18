//@ rule: fun.closure
fun twice(x: i64) -> i64 { return x * 2; }
fun main() {
    const t = String("owned");
    // The function is read after its arguments, which put another one there.
    var f = fun[move t](x: i64) -> i64 { return x + (t.len() as i64); };
    println(f"{f(1)} {f(if ON { f = twice; yield 4; } else { yield 1; })}");
    println(f"{f(f(3))}");
}
const ON = true;
