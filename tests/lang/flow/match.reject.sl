//@ rule: match.exhaustive
//@ rule: match.pattern
//@ rule: match.payload
enum E { A, B(i64, str), C(i64) }
fun f(x: E, n: i64, b: bool, s: str) {
    match x { E.A => {} E.C(_) => {} }            //~ S0033
    match b { true => {} }                        //~ S0033
    match n { 1 => {} }                           //~ S0033
    match n { 1 => {} 1 => {} _ => {} }           //~ S0033
    match n { _ => {} 1 => {} }                   //~ S0033
    match n { "a" => {} _ => {} }                 //~ S0027
    match s { "a" => {} "a" => {} _ => {} }       //~ S0033
    match s { 1 => {} _ => {} }                   //~ S0027
    match x { E.C(3) => {} _ => {} }              //~ S0027
    match x { E.B(a) => {} _ => {} }              //~ S0027
}
