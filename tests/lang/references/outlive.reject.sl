//@ rule: ref.outlive
//@ rule: ref.operators
fun local() -> *i64 { const x = 1; return x.&; }            //~ S0041
fun slice() -> []i64 { const a = [1, 2]; return a[..]; }    //~ S0041
fun text() -> usize { const v: str = f"{1}" as str; return v.len(); } //~ S0041
fun block() -> i64 {
    var p: *i64 = [0][0].&;
    { const x = 1; p = x.&; }
    return p.*;                                              //~ S0041
}
fun number() { const n = 1; _ = n.*; }                      //~ S0013
