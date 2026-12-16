//@ rule: coro.spawn
fun f() -> i64 { return 1; }
fun main() {
    const a = cor println("x"); //~ S0013
    const n = 5;
    const b = cor n; //~ S0013
    cor String("x"); //~ S0013
    cor panic("x"); //~ S0013
    const c = cor (f() + 1); //~ S0013
}
