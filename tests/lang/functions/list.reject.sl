//@ rule: fun.list
fun sum(xs: []i64) -> i64 { return 0; }
fun clear(xs: []mut i64) {}
fun kept(xs: []i64) -> []i64 { return xs; }
fun leaks() -> []i64 { return kept([1, 2]); } //~ S0041
fun f(n: i64) {
    _ = sum(["a"]);          //~ S0010
    _ = sum(n);              //~ S0010
    _ = sum(1, 2);           //~ S0016
    _ = sum();               //~ S0016
    const all = [1, 2];
    clear(all);              //~ S0005
    const s = String("a");
    const names = [move s];
    println(s.as_str());     //~ S0012
}
