//@ rule: result.unused
struct P { x: i64; fun get(self: *Self) -> i64 { return self.x; } }
fun n() -> i64 { return 1; }
fun opt() -> Option![i64] { return Option.Some(1); }
fun res() -> Result![i64, str] { return Result.Ok(1); }
fun same![T](x: T) -> T { return x; }
fun f(p: *P, ch: Chan![i64]) -> Result![(), str] {
    n();            //~ S0037
    p.get();        //~ S0037
    opt();          //~ S0037
    res()?;         //~ S0037
    same(p.x);      //~ S0037
    p.x + 1;        //~ S0037
    p.x == 1;       //~ S0037
    p.x;            //~ S0037
    wait cor n();   //~ S0037
    <-ch;           //~ S0037
    const g = n;
    g();            //~ S0037
    match p.x {
        0 => n(),   //~ S0037
        _ => 0,     //~ S0037
    }
    return Result.Ok(());
}
fun h![T](make: fun() -> T) { make(); } //~ S0037
