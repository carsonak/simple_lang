//@ rule: fun.rest
fun sum(...xs: []i64) -> i64 { return 0; }
fun log(level: i64, end: str = "!", ...words: []str) {}
fun one(x: i64) {}
fun kept(...xs: []i64) -> []i64 { return xs; }
fun leaks() -> []i64 { return kept(1, 2); } //~ S0041
fun f(xs: []i64, n: i64) {
    _ = sum("a");            //~ S0010
    _ = sum(...n);           //~ S0010
    _ = sum(...["a"]);       //~ S0010
    _ = sum(1, ...xs);       //~ S0057
    _ = sum(...xs, 1);       //~ S0057
    _ = sum(...xs, ...xs);   //~ S0057
    _ = sum(xs: xs);         //~ S0056
    log(...["a"], level: 1); //~ S0057
    log();                   //~ S0016
    one(...xs);              //~ S0057
    const g = sum;
    _ = g(...xs);            //~ S0057
}
