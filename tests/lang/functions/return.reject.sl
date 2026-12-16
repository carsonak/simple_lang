//@ rule: flow.return
//@ rule: flow.no_value
fun sign(x: i64) -> i64 { if x < 0 { return -1; } } //~ S0032
fun bare() -> i64 { return; }    //~ S0010
fun other() -> i64 { return "a"; } //~ S0010
fun nothing() { return 1; }      //~ S0010
fun use() { const a = nothing(); } //~ S0010
