//@ rule: fun.closure
//@ rule: fun.environment
fun adder(a: i64) -> fun(i64) -> i64 { return fun[a](b: i64) -> i64 { return a + b; }; }
fun keep() -> fun() -> str { const s = String("kept"); return fun[move s]() -> str { return "kept"; }; }
fun main() {
    const f = adder(3); const g = f;
    println(f"{f(4)} {g(5)} {keep()()}");
}
