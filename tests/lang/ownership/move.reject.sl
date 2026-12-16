//@ rule: move.use_after
//@ rule: move.borrowed
//@ rule: move.needed
fun take(s: String) {}
struct P { name: String; }
fun f(p: *P, c: bool) {
    const s = String("abc");
    take(s);               //~ S0023
    const t = String("abc");
    if c { take(move t); }
    take(move t);          //~ S0012
    take(move p.name);     //~ S0024
    const u = String("a");
    for { take(move u); }  //~ S0012
}
